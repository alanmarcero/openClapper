#pragma once

#include "../suite/ExtendedSettings.h"
#include "../suite/LastSessionState.h"
#include "../suite/LockFreeQueue.h"
#include "../suite/MidiCcMapping.h"
#include "../suite/PatchBankManager.h"
#include "../suite/StandaloneAudioBridge.h"

#include "ClapEngine.h"
#include "Parameters.h"
#include "suite/AbSlots.h"
#include "suite/ParameterUndo.h"
#include "suite/UserPresets.h"
#include <atomic>
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <mutex>
#include <set>

class OpenClapperProcessor : public juce::AudioProcessor,
                            private juce::AudioProcessorParameter::Listener,
                            private juce::AsyncUpdater,
                            private juce::Timer {
public:
    OpenClapperProcessor();
    ~OpenClapperProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    double getTailLengthSeconds() const override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "openClapper"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram_.load(); }
    void setCurrentProgram(int index) override;
    void selectPreset(int index);
    [[nodiscard]] int getSelectedPresetIndex() const noexcept { return selectedPreset_.load(); }
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    void triggerAudition() noexcept { auditionPending_.store(true); }
    void triggerPanic() noexcept;
    void syncLatencyIfNeeded();
    void servicePendingMidiProgram();

    suite::ExtendedSettings& extendedSettings() noexcept { return extendedSettings_; }
    const suite::ExtendedSettings& extendedSettings() const noexcept { return extendedSettings_; }
    void applyExtendedSettings(const suite::ExtendedSettings& next);
    suite::MtsEspClient& mtsClient() noexcept { return mtsClient_; }
    suite::PatchBankManager& patchManager() noexcept { return patchManager_; }

    void refreshPatchBanks();
    bool loadPatchRecord(const suite::PatchRecord& rec);
    bool saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId = {});
    void revertToSavedPatch();
    void initDefaultPatch();
    void mutateCurrentPatch(float amount);
    void copyPatchToClipboard();
    bool pastePatchFromClipboard();
    bool importPatchFile(const juce::File& file);
    bool exportPatchPackZip(const juce::File& dest);
    bool createUserPatchBank(const juce::String& name);
    bool renameUserPatchBank(const juce::String& bankId, const juce::String& newName);
    bool duplicateUserPatchBank(const juce::String& bankId);
    bool deleteUserPatchBank(const juce::String& bankId);

    [[nodiscard]] bool isParamLocked(const juce::String& id) const;
    void setParamLocked(const juce::String& id, bool locked);
    [[nodiscard]] juce::StringArray lockedParameterIds() const;

    void undo() { undo_.undo(); }
    void redo() { undo_.redo(); }
    [[nodiscard]] bool canUndo() const { return undo_.canUndo(); }
    [[nodiscard]] bool canRedo() const { return undo_.canRedo(); }

    void toggleAb();
    void copyAbAToB();
    void copyAbBToA();
    [[nodiscard]] bool isAbSlotB() const noexcept { return ab_.editingB(); }

    [[nodiscard]] juce::String userPresetName() const;
    // The loaded user or factory preset name, or "Custom sound".
    [[nodiscard]] juce::String presetName() const;
    // presetName() with " *" after any parameter edit since the last load or save.
    [[nodiscard]] juce::String presetDisplayName() const { return presetName() + (presetEdited_.load() ? " *" : ""); }
    void loadUserPreset(const juce::String& name);
    bool saveUserPreset(const juce::String& name);
    bool renameUserPreset(const juce::String& from, const juce::String& to);
    bool deleteUserPreset(const juce::String& name);
    suite::UserPresetStore& userPresets() noexcept { return userPresets_; }

    void setEditorSize(int width, int height) noexcept;
    [[nodiscard]] int editorWidth() const noexcept { return editorWidth_.load(); }
    [[nodiscard]] int editorHeight() const noexcept { return editorHeight_.load(); }

    /** Offline render of the current hit, using the same C3 audition as the editor. */
    [[nodiscard]] juce::File renderHitWav(const juce::File& destination);
    void serviceLockIn();
    [[nodiscard]] bool isClapLockedIn() const noexcept;

    juce::AudioProcessorValueTreeState parameters;
    MidiCcMapping midiCc{parameters};
    openclapper::params::ParamRefs paramRefs_{parameters};

    // The editor reads these two with exchange(). Each keeps its extreme since the last read.
    std::atomic<float> displayPeak{ 0.0f };
    std::atomic<float> displayLimiterGain{ 1.0f };
    std::atomic<float> displayBeatPhase{ 0.0f };
    std::atomic<float> displayBpm{ 138.0f };
    std::atomic<float> displayBeatsPerBar{ 4.0f };
    std::atomic<float> displayClapProgress{ 1.0f };
    std::atomic<float> displayVelocity{ 1.0f };
    std::atomic<uint32_t> displayTriggerCount{ 0 };
    std::atomic<uint32_t> displayDroppedCount{ 0 };

private:
    void timerCallback() override;
    int lastMidiPreset_ = -1;
    std::optional<bool> lastMidiLock_;
    enum class ApplyKind { session, slot, undo };

    void syncLocksToState();
    void loadLocksFromState(const juce::ValueTree& state);
    [[nodiscard]] juce::ValueTree captureSoundState();
    void applySoundTree(const juce::ValueTree& incoming, ApplyKind kind);
    void applyParameterChildren(const juce::ValueTree& tree, const juce::StringArray& lockedIds);
    void setUserPresetName(juce::String name);
    void parameterValueChanged(int index, float newValue) override;
    void parameterGestureChanged(int, bool) override {}
    void handleAsyncUpdate() override;
    [[nodiscard]] juce::AudioBuffer<float> renderHitBuffer(double& sampleRate, float outputGainDb) const;
    [[nodiscard]] bool playFrozen(juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi,
                                  const openclapper::core::Transport& transport);
    void storeFreeze(juce::AudioBuffer<float> buffer, double sampleRate);
    void clearFreeze();
    [[nodiscard]] bool writeWavFile(const juce::File& destination, const juce::AudioBuffer<float>& buffer, double sampleRate) const;

    struct Freeze {
        juce::AudioBuffer<float> audio;
        double sampleRate = 48000.0;
    };

    openclapper::core::ClapEngine engine_;
    std::atomic<bool> auditionPending_{ false };
    std::atomic<bool> panicPending_{ false };
    std::atomic<int> pendingMidiProgram_{ -1 };
    int midiBankMsb_ = 0;
    int midiBankLsb_ = 0;
    float pitchBendSemis_ = 0.0f;
    int reportedLatencySamples_ = openclapper::core::ClapEngine::kLatencySamples;
    std::atomic<int> currentProgram_{0}, selectedPreset_{0};
    std::atomic<int> editorWidth_{0}, editorHeight_{0};
    mutable juce::CriticalSection lockMutex_;
    std::set<juce::String> lockedParams_;
    juce::String userPresetName_;
    juce::ValueTree lastLoadedState_;
    juce::ValueTree clipboardState_;
    suite::ExtendedSettings extendedSettings_;
    mutable suite::TripleBuffer<suite::RtSettings> rtSettings_;
    suite::MtsEspClient mtsClient_;
    suite::PatchBankManager patchManager_;
    juce::File userBanksRoot_;
    // Host automation can call parameterValueChanged on the audio thread, so both are atomic.
    std::atomic<bool> presetEdited_{ false };
    std::atomic<int> loading_{ 0 };
    int presetParameterIndex_ = -1;
    int lockParameterIndex_ = -1;
    std::shared_ptr<const Freeze> freeze_;
    mutable std::mutex freezeMutex_;
    std::atomic<bool> lockRenderPending_{ false };
    std::atomic<bool> clearLockRequested_{ false };
    std::atomic<double> freezePlayhead_{ -1.0 };
    std::atomic<uint32_t> freezeTriggers_{ 0 };
    bool playingFreeze_ = false;
    suite::ParameterUndo undo_;
    suite::AbSlots ab_;
    suite::UserPresetStore userPresets_{ suite::UserPresetStore::defaultDirectory("openClapper") };
    suite::LastSessionState lastSession_{ *this, "openClapper" };
};
