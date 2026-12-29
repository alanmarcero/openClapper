#include "PluginProcessor.h"
#include "../suite/MidiCcSpans.h"
#include "Parameters.h"
#include "PluginEditor.h"
#include "Presets.h"
#include <algorithm>
#include <cmath>
#include <juce_audio_formats/juce_audio_formats.h>
#include <ranges>

OpenClapperProcessor::OpenClapperProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)
        .withOutput("Body", juce::AudioChannelSet::stereo(), false)
        .withOutput("Noise", juce::AudioChannelSet::stereo(), false)
        .withOutput("Transient", juce::AudioChannelSet::stereo(), false)
        .withOutput("Pre-clap", juce::AudioChannelSet::stereo(), false)),
      parameters(*this, nullptr, "PARAMETERS", openclapper::params::createParameterLayout()) {
    midiCc.setLockCallbacks(
        [this](const juce::String& id) { return isParamLocked(id); },
        [this](const juce::String& id, bool locked) { setParamLocked(id, locked); });
    undo_.setStateAccess(
        [this] { return captureSoundState(); },
        [this](const juce::ValueTree& tree) { applySoundTree(tree, ApplyKind::undo); });
    undo_.attach(*this);
    presetParameterIndex_ = parameters.getParameter(openclapper::params::kPreset)->getParameterIndex();
    lockParameterIndex_ = parameters.getParameter(openclapper::params::kLockIn)->getParameterIndex();
    std::ranges::for_each(getParameters(), [this](juce::AudioProcessorParameter* parameter) { parameter->addListener(this); });
    undo_.suspend();
    selectPreset(0);
    undo_.resume();
    undo_.clear();
    ab_.setBoth(captureSoundState());
    (void)suite::StandaloneAudioBridge::instance();
    extendedSettings_.qwertyCaptureEnabled = (wrapperType == wrapperType_Standalone);
    if (wrapperType != wrapperType_Undefined)
        extendedSettings_.loadDefaults("openClapper");
    rtSettings_.publish(extendedSettings_.rt);
    userBanksRoot_ = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                         .getChildFile("Alan Marcero")
                         .getChildFile("openClapper")
                         .getChildFile("UserBanks");
    patchManager_ = suite::PatchBankManager("openClapper");
    if (wrapperType != wrapperType_Undefined)
        patchManager_.loadDatabase();
    refreshPatchBanks();
    lastLoadedState_ = captureSoundState();
    syncLatencyIfNeeded();
    lastSession_.initialize();
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr) startTimerHz(30);
}

OpenClapperProcessor::~OpenClapperProcessor() {
    stopTimer();
    cancelPendingUpdate();
    lastSession_.shutdown();
    std::ranges::for_each(getParameters(), [this](juce::AudioProcessorParameter* parameter) { parameter->removeListener(this); });
}

void OpenClapperProcessor::timerCallback() {
    syncLatencyIfNeeded();
    servicePendingMidiProgram();
    const auto preset = midiCc.overrideFor(openclapper::params::kPreset);
    const int index = preset ? static_cast<int>(*preset) : -1;
    if (index >= 0 && index != lastMidiPreset_ && index != getCurrentProgram())
        setCurrentProgram(index);
    lastMidiPreset_ = index;
    const auto value = midiCc.overrideFor(openclapper::params::kLockIn);
    const std::optional<bool> midiLock = value ? std::optional<bool>{*value > 0.5f} : std::nullopt;
    if (midiLock != lastMidiLock_) {
        lastMidiLock_ = midiLock;
        const bool want = midiCc.valueFor(openclapper::params::kLockIn) > 0.5f;
        if (want != isClapLockedIn()) {
            lockRenderPending_.store(want);
            clearLockRequested_.store(!want);
            serviceLockIn();
        }
    }
}

// Loads change parameters too. They hold loading_ above 0, so only edits set the flag.
void OpenClapperProcessor::parameterValueChanged(int index, float newValue) {
    if (index == lockParameterIndex_) {
        if (loading_.load() != 0) return;
        if (newValue > 0.5f) {
            clearLockRequested_.store(false);
            lockRenderPending_.store(true);
        } else {
            lockRenderPending_.store(false);
            clearLockRequested_.store(true);
        }
        triggerAsyncUpdate();
        return;
    }
    if (index != presetParameterIndex_ && loading_.load() == 0) presetEdited_ = true;
}

void OpenClapperProcessor::prepareToPlay(double sampleRate, int) {
    engine_.prepare(sampleRate);
    syncLatencyIfNeeded();
}

void OpenClapperProcessor::triggerPanic() noexcept {
    panicPending_.store(true, std::memory_order_release);
    midiCc.clearPerformance();
}

void OpenClapperProcessor::syncLatencyIfNeeded() {
    const int target = extendedSettings_.rt.zeroLatencyMode ? 0 : openclapper::core::ClapEngine::kLatencySamples;
    if (target != reportedLatencySamples_ || getLatencySamples() != target) {
        reportedLatencySamples_ = target;
        setLatencySamples(target);
    }
}

void OpenClapperProcessor::servicePendingMidiProgram() {
    const int target = pendingMidiProgram_.exchange(-1, std::memory_order_acq_rel);
    if (target >= 0 && target < getNumPrograms())
        setCurrentProgram(target);
}

void OpenClapperProcessor::applyExtendedSettings(const suite::ExtendedSettings& next) {
    extendedSettings_ = next;
    rtSettings_.publish(extendedSettings_.rt);
    syncLatencyIfNeeded();
    lastSession_.markDirty();
}

double OpenClapperProcessor::getTailLengthSeconds() const {
    const auto value = [this](const char* id) { return midiCc.valueFor(id); };

    const double burstCount = value(openclapper::params::kPreBursts);
    const double spreadMs = value(openclapper::params::kPreSpread);
    const bool oneShot = value("amp_enabled") <= 0.5f;
    const double rawPreShiftMs = std::max(0.0, static_cast<double>(value(openclapper::params::kPreShift)));
    const double preShiftMs = oneShot ? rawPreShiftMs : 0.0;
    const double crowdWindowMs = static_cast<double>(value(openclapper::params::kCrowdDensity)) * 30.0;
    const double mainStartMs = preShiftMs + burstCount * std::max(0.0, spreadMs);
    const double activeBurstTailMs = std::max(mainStartMs, crowdWindowMs) + value(openclapper::params::kPreDecay) * 4.0;
    const bool hasBursts = burstCount > 0.0 || preShiftMs > 0.0 || crowdWindowMs > 0.0;
    const double burstTailMs = hasBursts ? activeBurstTailMs : 0.0;
    const double noiseTailMs = value(openclapper::params::kNoiseAttack)
        + value(openclapper::params::kNoiseHold)
        + value(openclapper::params::kNoiseDecay) * 4.0;
    const double mainTailMs = mainStartMs + std::max({
        noiseTailMs,
        value(openclapper::params::kToneDecay) * 6.0,
        20.0
    });
    const double adsrTail = value("amp_enabled") > 0.5f
        ? (value("amp_attack") + value("amp_decay") + value("amp_release")) / 1000.0 : 0.0;
    const double voiceTail = std::max(std::max(burstTailMs, mainTailMs) / 1000.0, adsrTail);

    const double reverseTail = value(openclapper::params::kReverseMode) > 0.0f
        && value(openclapper::params::kReverseMix) > 0.0f
        ? 2.0
        : 0.0;
    const int division = std::clamp(static_cast<int>(value("roll_division")), 0, 4);
    const double reportedBpm = displayBpm.load(std::memory_order_relaxed);
    const double bpm = std::isfinite(reportedBpm) && reportedBpm > 0.0 ? reportedBpm : 138.0;
    // The echo (0.35 feedback, 0.65 out) falls to -60 dB after 7.2 dotted-sixteenth repeats, at the tempo it clamps to.
    const double delayTail = value(openclapper::params::kEchoMix) > 0.001f ? 7.2 * 0.375 * 60.0 / std::clamp(bpm, 40.0, 260.0) : 0.0;
    const double fillTail = std::max(0.0f, value("roll_hits") - 1.0f) * openclapper::core::kRollDivisionBeats[static_cast<size_t>(division)] * 60.0 / bpm;
    const double effectInputTail = fillTail + std::max(voiceTail, reverseTail) + delayTail;

    if (value(openclapper::params::kReverbMix) <= 0.0f) {
        return effectInputTail;
    }

    const double gateMs = value(openclapper::params::kReverbGate);
    if (gateMs > 0.0) {
        return std::max(effectInputTail, fillTail + delayTail + (gateMs + openclapper::core::kReverbGateReleaseMs) / 1000.0);
    }

    return effectInputTail + value(openclapper::params::kReverbDecay) / 1000.0;
}

bool OpenClapperProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled()) {
        return false;
    }
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) return false;
    for (int bus = 1; bus < layouts.outputBuses.size(); ++bus) {
        const auto set = layouts.outputBuses[bus];
        if (set != juce::AudioChannelSet::disabled() && set != juce::AudioChannelSet::stereo()) return false;
    }
    return true;
}

void OpenClapperProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    for (int ch = 0; ch < numChannels; ++ch) {
        buffer.clear(ch, 0, numSamples);
    }

    if (numChannels < 2) {
        return;
    }

    // Transport acquisition
    openclapper::core::Transport transport;
    if (auto* playHead = getPlayHead(); playHead && wrapperType != wrapperType_Standalone) {
        if (auto posOpt = playHead->getPosition()) {
            if (posOpt->getBpm()) {
                transport.bpm = *posOpt->getBpm();
            }
            if (posOpt->getPpqPosition() && std::isfinite(*posOpt->getPpqPosition())) {
                transport.ppqPosition = *posOpt->getPpqPosition();
            }
            if (posOpt->getTimeSignature()) {
                transport.beatsPerBar = static_cast<double>(posOpt->getTimeSignature()->numerator);
                displayBeatsPerBar.store(static_cast<float>(transport.beatsPerBar));
            }
            transport.isPlaying = posOpt->getIsPlaying();
        }
    }

    const auto rt = rtSettings_.read();
    if (panicPending_.exchange(false, std::memory_order_acq_rel)) {
        engine_.panic();
        pitchBendSemis_ = 0.0f;
        freezePlayhead_.store(-1.0);
    }

    auto settings = openclapper::params::readSettings(paramRefs_, &midiCc);
    settings.zeroLatency = rt.zeroLatencyMode;
    settings.synth.pitchBendSemitones = pitchBendSemis_;
    if (!std::isfinite(transport.bpm) || transport.bpm <= 0.0) transport.bpm = 138.0;
    displayBpm.store(static_cast<float>(transport.bpm), std::memory_order_relaxed);
    if (playFrozen(buffer, midi, transport)) {
        if (wrapperType == wrapperType_Standalone) {
            auto& bridge = suite::StandaloneAudioBridge::instance();
            bridge.mixMetronomeIfEnabled(buffer.getWritePointer(0), buffer.getWritePointer(1), numSamples, getSampleRate());
            const float* chans[2] = { buffer.getReadPointer(0), buffer.getReadPointer(1) };
            bridge.tapAudioBlock(chans, 2, numSamples);
        }
        return;
    }
    const double beatsPerSample = transport.bpm / (60.0 * getSampleRate());
    const auto eventTransport = [&](int offset) {
        auto position = transport;
        if (position.ppqPosition) *position.ppqPosition += offset * beatsPerSample;
        return position;
    };
    std::array<int, 8> componentBusChannels;
    componentBusChannels.fill(-1);
    bool anyAuxEnabled = false;
    for (int bus = 1; bus < getBusCount(false) && bus <= 4; ++bus) {
        if (!getBus(false, bus)->isEnabled()) continue;
        for (int channel = 0; channel < 2; ++channel) {
            const int idx = getChannelIndexInProcessBlockBuffer(false, bus, channel);
            if (idx >= 0 && idx < numChannels) {
                componentBusChannels[static_cast<size_t>((bus - 1) * 2 + channel)] = idx;
                anyAuxEnabled = true;
            }
        }
    }

    float blockPeak = 0.0f;
    float blockLimiterGain = 1.0f;
    const auto render = [&](int start, int end) {
        if (end <= start) return;
        std::array<float*, 2> main{buffer.getWritePointer(0, start), buffer.getWritePointer(1, start)};
        std::array<float*, 8> components{};
        if (anyAuxEnabled) {
            for (size_t c = 0; c < 8; ++c) {
                const int idx = componentBusChannels[c];
                if (idx >= 0)
                    components[c] = buffer.getWritePointer(idx, start);
            }
        }
        engine_.process(settings, eventTransport(start), {}, main.data(), 2, end - start, {},
                        anyAuxEnabled ? std::span<float* const>(components) : std::span<float* const>{});
        blockPeak = std::max(blockPeak, engine_.currentPeak());
        blockLimiterGain = std::min(blockLimiterGain, engine_.currentLimiterGain());
    };

    if (auditionPending_.exchange(false)) {
        displayVelocity.store(1.0f, std::memory_order_relaxed);
        engine_.handleMidi(settings, eventTransport(0), {.noteNumber = openclapper::core::kBaseNote, .velocity = 1.0f, .audition = true});
    }
    const auto scaleType = static_cast<suite::ScaleLockType>(rt.scaleLockType);
    // Render between events so arbitrary MIDI density needs no audio-thread container growth.
    int cursor = 0;
    for (const auto meta : midi) {
        const int offset = std::clamp(meta.samplePosition, cursor, numSamples);
        render(cursor, offset);
        cursor = offset;
        if (meta.numBytes > 3) continue;
        const auto message = meta.getMessage();
        if (rt.midiChannelFilter > 0 && message.getChannel() > 0 && message.getChannel() != rt.midiChannelFilter)
            continue;
        if (message.isNoteOnOrOff()) {
            const int rawNote = message.getNoteNumber();
            const int note = (scaleType == suite::ScaleLockType::Off)
                ? rawNote
                : suite::applyScaleLock(rawNote, rt.scaleLockRoot, scaleType);
            const float rawVel = message.getFloatVelocity();
            const float velocity = message.isNoteOn() ? suite::shapeCurve01(rawVel, rt.velocityCurve) : rawVel;
            if (message.isNoteOn()) displayVelocity.store(velocity, std::memory_order_relaxed);
            engine_.handleMidi(settings, eventTransport(offset), {
                .noteNumber = note, .velocity = velocity,
                .noteOff = message.isNoteOff(), .channel = message.getChannel()});
        } else if (message.isPitchWheel()) {
            const float range = rt.pitchBendRangeOverride > 0 ? static_cast<float>(rt.pitchBendRangeOverride) : 2.0f;
            const float norm = (static_cast<float>(message.getPitchWheelValue()) - 8192.0f) / 8192.0f;
            pitchBendSemis_ = norm * range;
            settings.synth.pitchBendSemitones = pitchBendSemis_;
        } else if (message.isProgramChange()) {
            if (!rt.ignoreProgramChange) {
                const int bankOffset = (midiBankMsb_ * 128 + midiBankLsb_) * 128;
                const int target = bankOffset + message.getProgramChangeNumber();
                const int total = getNumPrograms();
                if (total > 0 && target >= 0 && target < total) {
                    pendingMidiProgram_.store(target, std::memory_order_release);
                    midiCc.clearPerformance();
                    settings = openclapper::params::readSettings(paramRefs_, &midiCc);
                    settings.zeroLatency = rt.zeroLatencyMode;
                    settings.synth.pitchBendSemitones = pitchBendSemis_;
                }
            }
        } else if (message.isController()) {
            const int ccNum = message.getControllerNumber();
            const int ccVal = message.getControllerValue();
            if (ccNum == 120) {
                engine_.panic();
                pitchBendSemis_ = 0.0f;
                settings.synth.pitchBendSemitones = 0.0f;
                continue;
            }
            if (ccNum == 123) {
                engine_.allNotesOff(settings);
                continue;
            }
            if (ccNum == 121) {
                midiCc.clearPerformance();
                pitchBendSemis_ = 0.0f;
                settings = openclapper::params::readSettings(paramRefs_, &midiCc);
                settings.zeroLatency = rt.zeroLatencyMode;
                settings.synth.pitchBendSemitones = 0.0f;
                const openclapper::core::MidiCcEvent cc{0, 121, 0};
                std::array<float*, 2> main{buffer.getWritePointer(0), buffer.getWritePointer(1)};
                engine_.process(settings, eventTransport(offset), {}, main.data(), 2, 0, std::span(&cc, 1));
                continue;
            }
            if (midiCc.applyCc(ccNum, ccVal)) {
                settings = openclapper::params::readSettings(paramRefs_, &midiCc);
                settings.zeroLatency = rt.zeroLatencyMode;
                settings.synth.pitchBendSemitones = pitchBendSemis_;
            } else {
                if (ccNum == 0) { midiBankMsb_ = ccVal; continue; }
                if (ccNum == 32) { midiBankLsb_ = ccVal; continue; }
                if (ccNum == 64) {
                    const bool down = rt.sustainInverted ? (ccVal < 64) : (ccVal >= 64);
                    engine_.setSustain(down, settings);
                    continue;
                }
            }
            const openclapper::core::MidiCcEvent cc{0, ccNum, ccVal};
            std::array<float*, 2> main{buffer.getWritePointer(0), buffer.getWritePointer(1)};
            engine_.process(settings, eventTransport(offset), {}, main.data(), 2, 0, std::span(&cc, 1));
        }
    }
    render(cursor, numSamples);
    if (wrapperType == wrapperType_Standalone) {
        auto& bridge = suite::StandaloneAudioBridge::instance();
        bridge.mixMetronomeIfEnabled(buffer.getWritePointer(0), buffer.getWritePointer(1), numSamples, getSampleRate());
        const float* chans[2] = { buffer.getReadPointer(0), buffer.getReadPointer(1) };
        bridge.tapAudioBlock(chans, 2, numSamples);
    }

    // Update GUI telemetry
    float shownPeak = displayPeak.load(std::memory_order_relaxed);
    while (blockPeak > shownPeak && !displayPeak.compare_exchange_weak(shownPeak, blockPeak)) {}
    float shownGain = displayLimiterGain.load(std::memory_order_relaxed);
    while (blockLimiterGain < shownGain && !displayLimiterGain.compare_exchange_weak(shownGain, blockLimiterGain)) {}
    displayDroppedCount.store(engine_.droppedNoteSerial());
    const float phase = engine_.currentBeatPhase();
    displayBeatPhase.store(transport.isPlaying ? phase - std::floor(phase) : -1.0f, std::memory_order_relaxed);
    displayClapProgress.store(engine_.currentClapProgress());
    displayTriggerCount.store(engine_.triggerSerial());
}

void OpenClapperProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    // Run the engine so a note-off during bypass still releases its voice.
    processBlock(buffer, midi);
    buffer.clear();
    displayPeak.store(0.0f);
}

juce::AudioProcessorEditor* OpenClapperProcessor::createEditor() {
    return new OpenClapperEditor(*this);
}

int OpenClapperProcessor::getNumPrograms() {
    return static_cast<int>(openclapper::presets::factoryPresets().size());
}

const juce::String OpenClapperProcessor::getProgramName(int index) {
    const auto& presets = openclapper::presets::factoryPresets();
    if (index >= 0 && index < static_cast<int>(presets.size())) {
        return presets[static_cast<size_t>(index)].name;
    }
    return {};
}

void OpenClapperProcessor::setCurrentProgram(int index) {
    if (index >= 0 && index < getNumPrograms()) selectPreset(index);
}

void OpenClapperProcessor::selectPreset(int index) {
    const auto& presets = openclapper::presets::factoryPresets();
    if (index < 0 || index >= static_cast<int>(presets.size())) return;
    undo_.group("Preset", [&] {
        selectedPreset_ = index;
        setUserPresetName({});
        ++loading_;
        auto lockedIds = lockedParameterIds();
        if (extendedSettings_.rt.lockMasterSection) {
            lockedIds.addIfNotAlreadyThere(openclapper::params::kOutputGain);
            lockedIds.addIfNotAlreadyThere(openclapper::params::kLimiterEnabled);
            lockedIds.addIfNotAlreadyThere(openclapper::params::kLimiterCeiling);
        }
        openclapper::presets::apply(presets[static_cast<size_t>(index)], parameters, lockedIds);
        --loading_;
        presetEdited_ = false;
        currentProgram_ = index;
        // Preset Index automation stays on the original 44 positions.
        if (index < openclapper::params::kHostProgramCount && !isParamLocked(openclapper::params::kPreset))
            if (auto* parameter = parameters.getParameter(openclapper::params::kPreset))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(static_cast<float>(index)));
    });
    lastLoadedState_ = captureSoundState();
    patchManager_.recordRecent("factory:" + juce::String(index));
    updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

bool OpenClapperProcessor::isParamLocked(const juce::String& id) const {
    const juce::ScopedLock guard(lockMutex_);
    return lockedParams_.contains(id);
}

void OpenClapperProcessor::setParamLocked(const juce::String& id, bool locked) {
    {
        const juce::ScopedLock guard(lockMutex_);
        if (locked) lockedParams_.insert(id);
        if (!locked) lockedParams_.erase(id);
    }
    syncLocksToState();
    lastSession_.markDirty();
}

juce::StringArray OpenClapperProcessor::lockedParameterIds() const {
    const juce::ScopedLock guard(lockMutex_);
    juce::StringArray ids;
    std::ranges::for_each(lockedParams_, [&](const juce::String& id) { ids.add(id); });
    return ids;
}

void OpenClapperProcessor::syncLocksToState() {
    const juce::ScopedLock guard(lockMutex_);
    auto tree = parameters.state.getOrCreateChildWithName("ParameterLocks", nullptr);
    tree.removeAllChildren(nullptr);
    std::ranges::for_each(lockedParams_, [&](const juce::String& id) {
        juce::ValueTree child("Lock");
        child.setProperty("id", id, nullptr);
        tree.addChild(child, -1, nullptr);
    });
}

void OpenClapperProcessor::loadLocksFromState(const juce::ValueTree& state) {
    const juce::ScopedLock guard(lockMutex_);
    lockedParams_.clear();
    const auto tree = state.getChildWithName("ParameterLocks");
    if (!tree.isValid()) return;
    std::ranges::for_each(std::views::iota(0, tree.getNumChildren()), [&](int i) {
        const auto id = tree.getChild(i).getProperty("id").toString();
        if (id.isNotEmpty()) lockedParams_.insert(id);
    });
}

juce::ValueTree OpenClapperProcessor::captureSoundState() {
    syncLocksToState();
    auto state = parameters.copyState();
    state.removeChild(state.getChildWithName("ABCompare"), nullptr);
    state.removeProperty("editor_width", nullptr);
    state.removeProperty("editor_height", nullptr);
    state.setProperty("selected_preset", selectedPreset_.load(), nullptr);
    state.setProperty("host_program", currentProgram_.load(), nullptr);
    state.setProperty("user_preset", userPresetName(), nullptr);
    state.setProperty("preset_edited", presetEdited_.load(), nullptr);
    state.setProperty("clap_bank", 4, nullptr);
    return state;
}

void OpenClapperProcessor::applyParameterChildren(const juce::ValueTree& tree, const juce::StringArray& lockedIds) {
    for (int index = 0; index < tree.getNumChildren(); ++index) {
        const auto child = tree.getChild(index);
        if (!child.hasProperty("id") || !child.hasProperty("value")) continue;
        const auto id = child.getProperty("id").toString();
        if (lockedIds.contains(id)) continue;
        if (auto* parameter = parameters.getParameter(id)) {
            const float value = static_cast<float>(child.getProperty("value"));
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        }
    }
}

void OpenClapperProcessor::applySoundTree(const juce::ValueTree& incoming, ApplyKind kind) {
    undo_.suspend();
    ++loading_;
    const bool prevLock = extendedSettings_.rt.lockMasterSection;
    const float prevDb = extendedSettings_.rt.masterVolumeDb;
    const int prevLimMode = extendedSettings_.rt.limiterMode;
    const float prevLimCeil = extendedSettings_.rt.limiterCeilingDb;
    const float prevOut = prevLock && parameters.getParameter(openclapper::params::kOutputGain)
        ? parameters.getParameter(openclapper::params::kOutputGain)->getValue() : 0.0f;
    const float prevLimOn = prevLock && parameters.getParameter(openclapper::params::kLimiterEnabled)
        ? parameters.getParameter(openclapper::params::kLimiterEnabled)->getValue() : 0.0f;
    const float prevCeil = prevLock && parameters.getParameter(openclapper::params::kLimiterCeiling)
        ? parameters.getParameter(openclapper::params::kLimiterCeiling)->getValue() : 0.0f;

    auto state = incoming.createCopy();
    if (kind == ApplyKind::session) {
        midiCc.restoreState(state);
        if (auto extTree = state.getChildWithName("OpenAMExtendedSettings"); extTree.isValid()) {
            if (auto extXml = extTree.createXml()) {
                suite::ExtendedSettings restored;
                restored.fromXml(extXml.get());
                if (prevLock) {
                    restored.rt.lockMasterSection = true;
                    restored.rt.masterVolumeDb = prevDb;
                    restored.rt.limiterMode = prevLimMode;
                    restored.rt.limiterCeilingDb = prevLimCeil;
                }
                extendedSettings_ = restored;
                rtSettings_.publish(extendedSettings_.rt);
                syncLatencyIfNeeded();
            }
        }
    }
    state.removeChild(state.getChildWithName("OpenAMExtendedSettings"), nullptr);
    state.removeChild(state.getChildWithName("MidiCcMappings"), nullptr);
    state.removeChild(state.getChildWithName("ABCompare"), nullptr);
    juce::MemoryBlock wavBlock;
    const auto wavText = state.getProperty("locked_wav").toString();
    constexpr int kMaxLockedWavBase64Chars = 32 * 1024 * 1024;
    constexpr size_t kMaxLockedWavBytes = 24u * 1024u * 1024u;
    constexpr juce::int64 kMaxLockedWavFrames = 384000 * 10;
    const bool hadWav = wavText.isNotEmpty()
        && wavText.length() <= kMaxLockedWavBase64Chars
        && wavBlock.fromBase64Encoding(wavText)
        && wavBlock.getSize() <= kMaxLockedWavBytes;
    state.removeProperty("locked_wav", nullptr);
    const int width = static_cast<int>(state.getProperty("editor_width", editorWidth_.load()));
    const int height = static_cast<int>(state.getProperty("editor_height", editorHeight_.load()));
    state.removeProperty("editor_width", nullptr);
    state.removeProperty("editor_height", nullptr);
    parameters.replaceState(state);
    if (prevLock && kind == ApplyKind::session) {
        if (auto* p = parameters.getParameter(openclapper::params::kOutputGain)) p->setValueNotifyingHost(prevOut);
        if (auto* p = parameters.getParameter(openclapper::params::kLimiterEnabled)) p->setValueNotifyingHost(prevLimOn);
        if (auto* p = parameters.getParameter(openclapper::params::kLimiterCeiling)) p->setValueNotifyingHost(prevCeil);
    }
    // replaceState skips a bool whose raw value rounds to the restored value.
    std::ranges::for_each(getParameters(), [](juce::AudioProcessorParameter* parameter) {
        if (auto* toggle = dynamic_cast<juce::AudioParameterBool*>(parameter)) parameter->setValue(toggle->get() ? 1.0f : 0.0f);
    });
    if (hadWav) {
        auto* wavStream = new juce::MemoryInputStream(wavBlock, false);
        juce::WavAudioFormat format;
        if (auto reader = std::unique_ptr<juce::AudioFormatReader>(format.createReaderFor(wavStream, true));
            reader != nullptr && reader->numChannels > 0 && reader->numChannels <= 8
            && reader->sampleRate >= 8000.0 && reader->sampleRate <= 384000.0
            && reader->lengthInSamples > 0 && reader->lengthInSamples <= kMaxLockedWavFrames) {
            juce::AudioBuffer<float> frozen(2, static_cast<int>(reader->lengthInSamples));
            if (reader->read(&frozen, 0, frozen.getNumSamples(), 0, true, true)) {
                storeFreeze(std::move(frozen), reader->sampleRate);
                lockRenderPending_.store(false);
                clearLockRequested_.store(false);
            }
        }
    } else if (parameters.getRawParameterValue(openclapper::params::kLockIn)->load() > 0.5f) {
        clearFreeze();
        lockRenderPending_.store(true);
    } else {
        clearFreeze();
        lockRenderPending_.store(false);
    }

    const int bank = static_cast<int>(state.getProperty("clap_bank", 0));
    if (bank < 3 && !state.getChildWithProperty("id", openclapper::params::kImpactPunch).isValid()) {
        if (auto* impactParam = parameters.getParameter(openclapper::params::kImpactPunch))
            impactParam->setValueNotifyingHost(impactParam->convertTo0to1(0.0f));
    }
    loadLocksFromState(state);
    const auto clampDelay = [this](const char* id) {
        auto* parameter = parameters.getParameter(id);
        const auto* raw = parameters.getRawParameterValue(id);
        if (parameter == nullptr || raw == nullptr) return;
        if (raw->load() > openclapper::core::kMaxTimingOffsetMs)
            parameter->setValueNotifyingHost(parameter->convertTo0to1(openclapper::core::kMaxTimingOffsetMs));
    };
    clampDelay(openclapper::params::kPreSpread);
    clampDelay(openclapper::params::kNoiseAttack);

    const int factoryCount = static_cast<int>(openclapper::presets::factoryPresets().size());
    const int legacyProgram = std::clamp(
        static_cast<int>(parameters.getRawParameterValue(openclapper::params::kPreset)->load()),
        0, openclapper::params::kHostProgramCount - 1);
    currentProgram_ = state.hasProperty("host_program")
        ? std::clamp(static_cast<int>(state.getProperty("host_program")), 0, factoryCount - 1)
        : legacyProgram;
    selectedPreset_ = bank == 4
        ? std::clamp(static_cast<int>(state.getProperty("selected_preset", currentProgram_.load())), -1, factoryCount - 1)
        : -1;
    setUserPresetName(state.getProperty("user_preset").toString());
    presetEdited_ = static_cast<bool>(state.getProperty("preset_edited"));

    if (kind == ApplyKind::session) {
        if (incoming.hasProperty("editor_width") && incoming.hasProperty("editor_height")) {
            editorWidth_ = std::clamp(width, 100, 8000);
            editorHeight_ = std::clamp(height, 100, 8000);
        }
        if (!ab_.read(incoming)) ab_.setBoth(captureSoundState());
        undo_.clear();
        undo_.selectHistory(ab_.editingB());
    }
    --loading_;
    undo_.resume();
    serviceLockIn();
}

void OpenClapperProcessor::getStateInformation(juce::MemoryBlock& destData) {
    serviceLockIn();
    if (ab_.hasSlots()) ab_.store(ab_.editingB(), captureSoundState());
    auto state = captureSoundState();
    std::shared_ptr<const Freeze> frozen;
    {
        std::lock_guard<std::mutex> guard(freezeMutex_);
        frozen = freeze_;
    }
    if (parameters.getRawParameterValue(openclapper::params::kLockIn)->load() > 0.5f
        && frozen != nullptr && frozen->audio.getNumSamples() > 0) {
        juce::MemoryBlock wav;
        std::unique_ptr<juce::OutputStream> stream(new juce::MemoryOutputStream(wav, false));
        juce::WavAudioFormat format;
        auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
            .withSampleRate(frozen->sampleRate)
            .withNumChannels(2)
            .withBitsPerSample(24));
        if (writer != nullptr && writer->writeFromAudioSampleBuffer(frozen->audio, 0, frozen->audio.getNumSamples())) {
            writer.reset();
            state.setProperty("locked_wav", wav.toBase64Encoding(), nullptr);
        }
    }
    if (editorWidth_.load() > 0) state.setProperty("editor_width", editorWidth_.load(), nullptr);
    if (editorHeight_.load() > 0) state.setProperty("editor_height", editorHeight_.load(), nullptr);
    ab_.write(state);
    midiCc.writeState(state);
    if (auto extXml = extendedSettings_.toXml()) {
        auto extTree = juce::ValueTree::fromXml(*extXml);
        if (extTree.isValid()) {
            if (auto prev = state.getChildWithName("OpenAMExtendedSettings"); prev.isValid())
                state.removeChild(prev, nullptr);
            state.appendChild(extTree, nullptr);
        }
    }
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    copyXmlToBinary(*xml, destData);
}

void OpenClapperProcessor::setStateInformation(const void* data, int sizeInBytes) {
    if (lastSession_.shouldIgnoreIncomingState()) return;
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(parameters.state.getType())) {
        {
            auto suppressDirty = lastSession_.suppressMarkingDirty();
            applySoundTree(juce::ValueTree::fromXml(*xmlState), ApplyKind::session);
        }
        lastSession_.onExternalStateRestored();
    }
}

void OpenClapperProcessor::setUserPresetName(juce::String name) {
    const juce::ScopedLock guard(lockMutex_);
    userPresetName_ = std::move(name);
}

juce::String OpenClapperProcessor::userPresetName() const {
    const juce::ScopedLock guard(lockMutex_);
    return userPresetName_;
}

juce::String OpenClapperProcessor::presetName() const {
    const auto user = userPresetName();
    if (user.isNotEmpty()) return user;
    const auto& bank = openclapper::presets::factoryPresets();
    const int index = selectedPreset_.load();
    if (index < 0 || index >= static_cast<int>(bank.size())) return "Custom sound";
    return bank[static_cast<size_t>(index)].name;
}

void OpenClapperProcessor::setEditorSize(int width, int height) noexcept {
    if (width > 0 && height > 0) {
        const int prevW = editorWidth_.exchange(width);
        const int prevH = editorHeight_.exchange(height);
        if (getActiveEditor() != nullptr && ((prevW > 0 && prevW != width) || (prevH > 0 && prevH != height)))
            lastSession_.markDirty();
    }
}

void OpenClapperProcessor::toggleAb() {
    if (!ab_.hasSlots()) ab_.setBoth(captureSoundState());
    undo_.suspend();
    ab_.store(ab_.editingB(), captureSoundState());
    ab_.setEditingB(!ab_.editingB());
    applySoundTree(ab_.slot(ab_.editingB()), ApplyKind::slot);
    undo_.resume();
    undo_.selectHistory(ab_.editingB());
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenClapperProcessor::copyAbAToB() {
    if (!ab_.hasSlots()) ab_.setBoth(captureSoundState());
    undo_.suspend();
    ab_.store(ab_.editingB(), captureSoundState());
    ab_.copyAToB();
    if (ab_.editingB()) applySoundTree(ab_.slot(true), ApplyKind::slot);
    undo_.resume();
    undo_.clearHistory(true);
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenClapperProcessor::copyAbBToA() {
    if (!ab_.hasSlots()) ab_.setBoth(captureSoundState());
    undo_.suspend();
    ab_.store(ab_.editingB(), captureSoundState());
    ab_.copyBToA();
    if (!ab_.editingB()) applySoundTree(ab_.slot(false), ApplyKind::slot);
    undo_.resume();
    undo_.clearHistory(false);
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenClapperProcessor::loadUserPreset(const juce::String& name) {
    auto tree = userPresets_.load(name);
    if (!tree) return;
    undo_.group("User preset", [&] {
        ++loading_;
        auto lockedIds = lockedParameterIds();
        if (extendedSettings_.rt.lockMasterSection) {
            lockedIds.addIfNotAlreadyThere(openclapper::params::kOutputGain);
            lockedIds.addIfNotAlreadyThere(openclapper::params::kLimiterEnabled);
            lockedIds.addIfNotAlreadyThere(openclapper::params::kLimiterCeiling);
        }
        applyParameterChildren(*tree, lockedIds);
        --loading_;
        selectedPreset_ = -1;
        setUserPresetName(suite::UserPresetStore::sanitise(name));
        presetEdited_ = false;
    });
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

bool OpenClapperProcessor::saveUserPreset(const juce::String& name) {
    const auto clean = suite::UserPresetStore::sanitise(name);
    if (clean.isEmpty()) return false;
    if (!userPresets_.save(clean, captureSoundState())) return false;
    setUserPresetName(clean);
    selectedPreset_ = -1;
    presetEdited_ = false;
    lastLoadedState_ = captureSoundState();
    refreshPatchBanks();
    return true;
}

bool OpenClapperProcessor::renameUserPreset(const juce::String& from, const juce::String& to) {
    if (!userPresets_.rename(from, to)) return false;
    if (userPresetName() == suite::UserPresetStore::sanitise(from))
        setUserPresetName(suite::UserPresetStore::sanitise(to));
    return true;
}

bool OpenClapperProcessor::deleteUserPreset(const juce::String& name) {
    if (!userPresets_.remove(name)) return false;
    if (userPresetName() == suite::UserPresetStore::sanitise(name)) setUserPresetName({});
    return true;
}

void OpenClapperProcessor::handleAsyncUpdate() {
    serviceLockIn();
}

void OpenClapperProcessor::serviceLockIn() {
    if (clearLockRequested_.exchange(false)) clearFreeze();
    if (midiCc.valueFor(openclapper::params::kLockIn) <= 0.5f) {
        lockRenderPending_.store(false);
        clearFreeze();
        return;
    }
    if (!lockRenderPending_.exchange(false)) return;
    double sampleRate = 48000.0;
    const float hostGain = parameters.getRawParameterValue(openclapper::params::kOutputGain)->load();
    storeFreeze(renderHitBuffer(sampleRate, hostGain), sampleRate);
}

bool OpenClapperProcessor::isClapLockedIn() const noexcept {
    std::lock_guard<std::mutex> guard(freezeMutex_);
    return freeze_ != nullptr && freeze_->audio.getNumSamples() > 0;
}

void OpenClapperProcessor::storeFreeze(juce::AudioBuffer<float> buffer, double sampleRate) {
    auto freeze = std::make_shared<Freeze>();
    freeze->audio = std::move(buffer);
    freeze->sampleRate = sampleRate;
    std::lock_guard<std::mutex> guard(freezeMutex_);
    freeze_ = std::move(freeze);
    freezePlayhead_.store(-1.0);
}

void OpenClapperProcessor::clearFreeze() {
    std::lock_guard<std::mutex> guard(freezeMutex_);
    freeze_.reset();
    freezePlayhead_.store(-1.0);
}

juce::AudioBuffer<float> OpenClapperProcessor::renderHitBuffer(double& sampleRate, float outputGainDb) const {
    sampleRate = 48000.0;
    const int samples = std::clamp(
        static_cast<int>(std::ceil((getTailLengthSeconds() + 0.2) * sampleRate)),
        static_cast<int>(sampleRate * 0.4),
        static_cast<int>(sampleRate * 12.0));

    openclapper::core::ClapEngine engine;
    engine.prepare(sampleRate);
    auto settings = openclapper::params::readSettings(paramRefs_, &midiCc);
    settings.effects.outputGainDb = outputGainDb;
    openclapper::core::Transport transport;
    transport.bpm = 138.0;
    transport.ppqPosition = 0.0;
    transport.beatsPerBar = 4.0;
    transport.isPlaying = false;
    const openclapper::core::MidiTrigger trigger{.noteNumber = openclapper::core::kBaseNote, .velocity = 1.0f, .audition = true};

    juce::AudioBuffer<float> buffer(2, samples);
    buffer.clear();
    int rendered = 0;
    while (rendered < samples) {
        const int block = std::min(512, samples - rendered);
        float* channels[] = {buffer.getWritePointer(0, rendered), buffer.getWritePointer(1, rendered)};
        if (rendered == 0)
            engine.process(settings, transport, std::span(&trigger, 1), channels, 2, block);
        else
            engine.process(settings, transport, {}, channels, 2, block);
        rendered += block;
    }

    const int fade = std::min(samples, static_cast<int>(sampleRate * 0.01));
    for (int index = 0; index < fade; ++index) {
        const float gain = static_cast<float>(fade - index) / static_cast<float>(fade);
        buffer.applyGain(samples - fade + index, 1, gain);
    }
    return buffer;
}

bool OpenClapperProcessor::writeWavFile(const juce::File& destination, const juce::AudioBuffer<float>& buffer, double sampleRate) const {
    if (destination == juce::File()) return false;
    destination.getParentDirectory().createDirectory();
    if (destination.existsAsFile()) destination.deleteFile();
    juce::WavAudioFormat format;
    std::unique_ptr<juce::OutputStream> stream(destination.createOutputStream());
    if (stream == nullptr) return false;
    auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
        .withSampleRate(sampleRate)
        .withNumChannels(2)
        .withBitsPerSample(24));
    // Each render starts with the limiter delay. Skip it, so that the file starts on the hit.
    const int start = std::min(openclapper::core::ClapEngine::kLatencySamples, buffer.getNumSamples());
    return writer != nullptr && writer->writeFromAudioSampleBuffer(buffer, start, buffer.getNumSamples() - start);
}

bool OpenClapperProcessor::playFrozen(juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi,
                                      const openclapper::core::Transport& transport) {
    std::shared_ptr<const Freeze> frozen;
    {
        std::lock_guard<std::mutex> guard(freezeMutex_);
        frozen = freeze_;
    }
    if (midiCc.valueFor(openclapper::params::kLockIn) <= 0.5f || frozen == nullptr || frozen->audio.getNumSamples() < 2) {
        if (playingFreeze_) {
            engine_.reset();
            playingFreeze_ = false;
        }
        return false;
    }
    if (!playingFreeze_) {
        engine_.reset();
        playingFreeze_ = true;
    }

    const int frames = frozen->audio.getNumSamples();
    const float* left = frozen->audio.getReadPointer(0);
    const float* right = frozen->audio.getReadPointer(1);
    const double hostRate = getSampleRate() > 0.0 ? getSampleRate() : frozen->sampleRate;
    const double step = frozen->sampleRate / hostRate;
    // The render holds the limiter delay. Skip the part of it that the host does not compensate.
    const double delaySkip = openclapper::core::ClapEngine::kLatencySamples - getLatencySamples() * step;
    double position = freezePlayhead_.load();
    int restart = auditionPending_.exchange(false) ? 0 : -1;
    for (const auto meta : midi) {
        if (meta.numBytes > 3) continue;
        const auto message = meta.getMessage();
        if (message.isController()) {
            const int ccNum = message.getControllerNumber();
            if (ccNum == 120 || ccNum == 123) {
                position = -1.0;
                restart = -1;
                continue;
            }
            if (ccNum == 121) {
                midiCc.clearPerformance();
                continue;
            }
        }
        if (restart >= 0 || !message.isNoteOn()) continue;
        restart = std::clamp(meta.samplePosition, 0, buffer.getNumSamples());
        displayVelocity.store(message.getFloatVelocity(), std::memory_order_relaxed);
        freezeTriggers_.fetch_add(1);
    }

    float peak = 0.0f;
    const auto* rawGain = parameters.getRawParameterValue(openclapper::params::kOutputGain);
    renderMidiCcSpans(midi, buffer.getNumSamples(), midiCc, [&](int start, int length) {
        const float gain = juce::Decibels::decibelsToGain(midiCc.valueFor(rawGain) - rawGain->load(std::memory_order_relaxed));
        for (int i = start; i < start + length; ++i) {
            if (i == restart) position = delaySkip;
            float sampleL = 0.0f;
            float sampleR = 0.0f;
            if (position >= 0.0 && position < static_cast<double>(frames - 1)) {
                const int index = static_cast<int>(position);
                const float fraction = static_cast<float>(position - static_cast<double>(index));
                sampleL = left[index] + fraction * (left[index + 1] - left[index]);
                sampleR = right[index] + fraction * (right[index + 1] - right[index]);
                position += step;
                if (position >= frames) position = -1.0;
            } else if (position >= 0.0) {
                position = -1.0;
            }
            sampleL *= gain;
            sampleR *= gain;
            buffer.setSample(0, i, sampleL);
            if (buffer.getNumChannels() > 1) buffer.setSample(1, i, sampleR);
            peak = std::max(peak, std::max(std::abs(sampleL), std::abs(sampleR)));
        }
    });
    freezePlayhead_.store(position);

    float shownPeak = displayPeak.load(std::memory_order_relaxed);
    while (peak > shownPeak && !displayPeak.compare_exchange_weak(shownPeak, peak)) {}
    displayLimiterGain.store(1.0f);
    const float phase = transport.ppqPosition ? static_cast<float>(*transport.ppqPosition) : 0.0f;
    displayBeatPhase.store(transport.isPlaying ? phase - std::floor(phase) : -1.0f, std::memory_order_relaxed);
    displayClapProgress.store(position >= 0.0 ? static_cast<float>(position / frames) : 1.0f);
    displayTriggerCount.store(freezeTriggers_.load());
    return true;
}

juce::File OpenClapperProcessor::renderHitWav(const juce::File& destination) {
    if (destination == juce::File()) return {};
    serviceLockIn();
    std::shared_ptr<const Freeze> frozen;
    {
        std::lock_guard<std::mutex> guard(freezeMutex_);
        frozen = freeze_;
    }
    if (frozen != nullptr && frozen->audio.getNumSamples() > 0
        && writeWavFile(destination, frozen->audio, frozen->sampleRate))
        return destination;
    double sampleRate = 48000.0;
    const auto buffer = renderHitBuffer(sampleRate, midiCc.valueFor(openclapper::params::kOutputGain));
    return writeWavFile(destination, buffer, sampleRate) ? destination : juce::File();
}

void OpenClapperProcessor::refreshPatchBanks() {
    std::vector<suite::BankRecord> banks;
    suite::BankRecord factory;
    factory.id = "factory";
    factory.name = "Factory Bank";
    factory.kind = suite::BankKind::Factory;
    factory.readOnly = true;
    factory.originalIndex = 0;

    const auto& presetList = openclapper::presets::factoryPresets();
    factory.patches.reserve(presetList.size());
    for (size_t i = 0; i < presetList.size(); ++i) {
        const juce::String fullName(presetList[i].name);
        const auto family = fullName.upToFirstOccurrenceOf(" / ", false, false);
        suite::PatchRecord rec;
        rec.uri = "factory:" + juce::String(static_cast<int>(i));
        rec.bankId = "factory";
        rec.bankIndex = 0;
        rec.slotIndex = static_cast<int>(i);
        rec.name = fullName;
        rec.nativeCategory = family.isNotEmpty() ? family : "Clap";
        rec.stdCategory = "Percussion/Drum";
        rec.readOnly = true;
        rec.contentHash = suite::fnv1a64(fullName.toRawUTF8(), static_cast<size_t>(fullName.getNumBytesAsUTF8()));
        factory.patches.push_back(std::move(rec));
    }
    banks.push_back(std::move(factory));

    auto scanUserBank = [&](const juce::String& bankId, const juce::String& bankName, const juce::File& folder, int idx) {
        suite::BankRecord bank;
        bank.id = bankId;
        bank.name = bankName;
        bank.kind = suite::BankKind::User;
        bank.readOnly = false;
        bank.originalIndex = idx;
        bank.folderPath = folder;
        if (folder.isDirectory()) {
            auto files = folder.findChildFiles(juce::File::findFiles, false, "*.xml;*.oclpreset;*.fxp");
            files.sort();
            int slot = 0;
            for (const auto& f : files) {
                if (f.getFileName().equalsIgnoreCase("favorites.xml")) continue;
                suite::PatchRecord rec;
                rec.uri = bankId + "::" + f.getFileNameWithoutExtension();
                rec.bankId = bankId;
                rec.bankIndex = idx;
                rec.slotIndex = slot++;
                rec.name = f.getFileNameWithoutExtension();
                rec.nativeCategory = bankName;
                rec.stdCategory = "Percussion/Drum";
                rec.readOnly = false;
                rec.sourceFile = f;
                juce::MemoryBlock bytes;
                if (f.loadFileAsData(bytes) && bytes.getSize() > 0)
                    rec.contentHash = suite::fnv1a64(bytes.getData(), bytes.getSize());
                bank.patches.push_back(std::move(rec));
            }
        }
        banks.push_back(std::move(bank));
    };

    scanUserBank("user_default", "User Presets", userPresets_.directory(), 1);
    if (userBanksRoot_.isDirectory()) {
        int idx = 2;
        for (const auto& sub : userBanksRoot_.findChildFiles(juce::File::findDirectories, false))
            scanUserBank("user_" + sub.getFileName(), sub.getFileName(), sub, idx++);
    }
    patchManager_.setBanks(std::move(banks));
}

bool OpenClapperProcessor::loadPatchRecord(const suite::PatchRecord& rec) {
    if (rec.bankId == "factory") {
        if (rec.slotIndex < 0 || rec.slotIndex >= getNumPrograms()) return false;
        selectPreset(rec.slotIndex);
        return true;
    }
    if (rec.bankId == "user_default" && userPresets_.load(rec.name).has_value()) {
        loadUserPreset(rec.name);
        patchManager_.recordRecent(rec.uri);
        return true;
    }
    if (!rec.sourceFile.existsAsFile()) return false;
    const bool ok = importPatchFile(rec.sourceFile);
    if (ok) patchManager_.recordRecent(rec.uri);
    return ok;
}

bool OpenClapperProcessor::saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId) {
    const auto clean = suite::UserPresetStore::sanitise(name);
    if (clean.isEmpty()) return false;
    if (bankId.isEmpty() || bankId == "user_default")
        return saveUserPreset(clean);
    juce::File folder = userPresets_.directory();
    for (const auto& b : patchManager_.banks()) {
        if (!b.readOnly && b.id == bankId && b.folderPath != juce::File()) {
            folder = b.folderPath;
            break;
        }
    }
    if (!folder.createDirectory()) return false;
    auto xml = captureSoundState().createXml();
    if (xml == nullptr) return false;
    if (!xml->writeTo(folder.getChildFile(clean + ".xml"))) return false;
    setUserPresetName(clean);
    selectedPreset_ = -1;
    presetEdited_ = false;
    lastLoadedState_ = captureSoundState();
    refreshPatchBanks();
    return true;
}

void OpenClapperProcessor::revertToSavedPatch() {
    if (lastLoadedState_.isValid()) {
        undo_.group("Revert Patch", [&] {
            applySoundTree(lastLoadedState_, ApplyKind::slot);
        });
        presetEdited_ = false;
        updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
        lastSession_.markDirty();
        return;
    }
    const int idx = selectedPreset_.load();
    if (idx >= 0 && idx < getNumPrograms())
        selectPreset(idx);
}

void OpenClapperProcessor::initDefaultPatch() {
    undo_.group("Init Patch", [&] {
        ++loading_;
        for (auto* p : getParameters()) {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p);
            if (ranged == nullptr) continue;
            if (isParamLocked(ranged->paramID)) continue;
            if (extendedSettings_.rt.lockMasterSection
                && (ranged->paramID == openclapper::params::kOutputGain
                    || ranged->paramID == openclapper::params::kLimiterEnabled
                    || ranged->paramID == openclapper::params::kLimiterCeiling))
                continue;
            if (ranged->paramID == openclapper::params::kPreset || ranged->paramID == openclapper::params::kLockIn) continue;
            ranged->setValueNotifyingHost(ranged->getDefaultValue());
        }
        --loading_;
        selectedPreset_ = -1;
        setUserPresetName("Init Clap");
        presetEdited_ = false;
    });
    lastLoadedState_ = captureSoundState();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenClapperProcessor::mutateCurrentPatch(float amount) {
    undo_.group("Mutate Patch", [&] {
        suite::PatchBankManager::mutateApvtsParameters(
            parameters,
            amount,
            [this](const juce::String& id) { return isParamLocked(id); },
            [](const juce::String& id) {
                return id == openclapper::params::kOutputGain
                    || id == openclapper::params::kLimiterEnabled
                    || id == openclapper::params::kLimiterCeiling
                    || id == openclapper::params::kPreset
                    || id == openclapper::params::kLockIn;
            },
            static_cast<uint32_t>(juce::Time::getHighResolutionTicks()));
        presetEdited_ = true;
    });
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenClapperProcessor::copyPatchToClipboard() {
    clipboardState_ = captureSoundState();
}

bool OpenClapperProcessor::pastePatchFromClipboard() {
    if (!clipboardState_.isValid()) return false;
    undo_.group("Paste Patch", [&] {
        ++loading_;
        applyParameterChildren(clipboardState_, lockedParameterIds());
        --loading_;
        presetEdited_ = true;
    });
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
    return true;
}

bool OpenClapperProcessor::importPatchFile(const juce::File& file) {
    if (!file.existsAsFile()) return false;
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext == ".zip") {
        const auto dest = userBanksRoot_.getChildFile(file.getFileNameWithoutExtension());
        std::vector<juce::File> extracted;
        if (!suite::PatchBankManager::extractZipToFolder(file, dest, extracted)) return false;
        refreshPatchBanks();
        return true;
    }
    if (ext == ".fxp") {
        juce::MemoryBlock chunk;
        juce::String patchName;
        if (!suite::PatchBankManager::readFxpChunk(file, patchName, chunk)) return false;
        std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(chunk.getData(), static_cast<int>(chunk.getSize())));
        if (xml == nullptr) xml = juce::XmlDocument::parse(chunk.toString());
        if (xml == nullptr) return false;
        const auto tree = juce::ValueTree::fromXml(*xml);
        if (!tree.isValid()) return false;
        undo_.group("Import Patch", [&] {
            ++loading_;
            applyParameterChildren(tree, lockedParameterIds());
            --loading_;
            selectedPreset_ = -1;
            setUserPresetName(patchName.isNotEmpty() ? patchName : file.getFileNameWithoutExtension());
            presetEdited_ = false;
        });
        lastLoadedState_ = captureSoundState();
        updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
        lastSession_.markDirty();
        return true;
    }
    auto xml = juce::XmlDocument::parse(file);
    if (xml == nullptr) {
        juce::MemoryBlock bytes;
        if (file.loadFileAsData(bytes) && bytes.getSize() > 0)
            xml = getXmlFromBinary(bytes.getData(), static_cast<int>(bytes.getSize()));
    }
    if (xml == nullptr) return false;
    const auto tree = juce::ValueTree::fromXml(*xml);
    if (!tree.isValid()) return false;
    undo_.group("Import Patch", [&] {
        ++loading_;
        applyParameterChildren(tree, lockedParameterIds());
        --loading_;
        selectedPreset_ = -1;
        setUserPresetName(file.getFileNameWithoutExtension());
        presetEdited_ = false;
    });
    lastLoadedState_ = captureSoundState();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
    return true;
}

bool OpenClapperProcessor::exportPatchPackZip(const juce::File& destZip) {
    std::vector<juce::File> files;
    for (const auto& b : patchManager_.banks()) {
        if (b.readOnly) continue;
        for (const auto& p : b.patches)
            if (p.sourceFile.existsAsFile()) files.push_back(p.sourceFile);
    }
    if (patchManager_.databaseFile().existsAsFile())
        files.push_back(patchManager_.databaseFile());
    if (files.empty()) {
        const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("openClapper-export-" + juce::String(juce::Time::currentTimeMillis()) + ".fxp");
        juce::MemoryBlock bin;
        if (auto xml = captureSoundState().createXml())
            copyXmlToBinary(*xml, bin);
        suite::PatchBankManager::writeFxpChunk(tmp, 0x4F636C70u /* Oclp */, presetName(), bin);
        files.push_back(tmp);
        const bool ok = suite::PatchBankManager::exportFilesToZip(destZip, files);
        tmp.deleteFile();
        return ok;
    }
    return suite::PatchBankManager::exportFilesToZip(destZip, files);
}

bool OpenClapperProcessor::createUserPatchBank(const juce::String& name) {
    const auto clean = suite::UserPresetStore::sanitise(name);
    if (clean.isEmpty()) return false;
    if (!userBanksRoot_.createDirectory()) return false;
    if (!userBanksRoot_.getChildFile(clean).createDirectory()) return false;
    refreshPatchBanks();
    return true;
}

bool OpenClapperProcessor::renameUserPatchBank(const juce::String& bankId, const juce::String& newName) {
    const auto clean = suite::UserPresetStore::sanitise(newName);
    if (clean.isEmpty() || bankId == "factory" || bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        const auto target = b.folderPath.getSiblingFile(clean);
        if (target.exists()) return false;
        if (!b.folderPath.moveFileTo(target)) return false;
        refreshPatchBanks();
        return true;
    }
    return false;
}

bool OpenClapperProcessor::duplicateUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || !b.folderPath.isDirectory()) continue;
        if (!userBanksRoot_.createDirectory()) return false;
        const auto target = userBanksRoot_.getNonexistentChildFile(b.name + " Copy", "");
        if (!b.folderPath.copyDirectoryTo(target)) return false;
        refreshPatchBanks();
        return true;
    }
    return false;
}

bool OpenClapperProcessor::deleteUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory" || bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        if (!b.folderPath.deleteRecursively()) return false;
        refreshPatchBanks();
        return true;
    }
    return false;
}

// Juce plugin entry point
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new OpenClapperProcessor();
}
