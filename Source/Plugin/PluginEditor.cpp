#include "PluginEditor.h"
#include "Presets.h"
#include "BinaryData.h"
#include "Theme.h"
#include "suite/FamilyLayout.h"

using namespace openclapper;

namespace {
constexpr int kHeaderHeight = 88;
constexpr int kSuiteHeight = 44;
constexpr int kNavHeight = 61;
constexpr int kDesignWidth = suite::kFamilyDesignWidth;
constexpr int kDesignHeight = 868;
constexpr float kMinScale = suite::kFamilyMinScalePercent / 100.0f;
constexpr float kMaxScale = static_cast<float>(suite::kFamilyMaxScale);

std::vector<juce::String> factoryNames() {
    std::vector<juce::String> names;
    for (const auto& preset : presets::factoryPresets()) names.emplace_back(preset.name);
    return names;
}

bool hasActiveTextEditor(const juce::Component& root) {
    if (const auto* focused = juce::Component::getCurrentlyFocusedComponent();
        focused != nullptr && (focused == &root || root.isParentOf(focused))) {
        if (dynamic_cast<const juce::TextEditor*>(focused) != nullptr
            || focused->findParentComponentOfClass<juce::TextEditor>() != nullptr)
            return true;
    }
    const auto hasEditingLabel = [](const auto& self, const juce::Component& parent) -> bool {
        return std::ranges::any_of(parent.getChildren(), [&](const juce::Component* child) {
            if (!child->isVisible()) return false;
            if (const auto* label = dynamic_cast<const juce::Label*>(child); label != nullptr && label->isBeingEdited())
                return true;
            return self(self, *child);
        });
    };
    return hasEditingLabel(hasEditingLabel, root);
}
}

OpenClapperEditor::OpenClapperEditor(OpenClapperProcessor& instrument)
    : AudioProcessorEditor(&instrument), processor_(instrument),
      browser_(processor_.userPresets(), factoryNames()), waveform_(instrument),
      hitLight_(instrument.displayTriggerCount.load(), instrument.displayDroppedCount.load()) {
    hand_ = juce::Drawable::createFromImageData(BinaryData::claphand_svg, BinaryData::claphand_svgSize);
    const auto& bank = presets::factoryPresets();
    juce::String family;
    juce::PopupMenu sounds;
    int id = 1;
    std::ranges::for_each(bank, [&](const auto& preset) {
        const juce::String name(preset.name);
        const auto nextFamily = name.upToFirstOccurrenceOf(" / ", false, false);
        if (family != nextFamily && sounds.getNumItems() > 0) {
            presets_.getRootMenu()->addSubMenu(family, sounds);
            sounds.clear();
        }
        family = nextFamily;
        sounds.addItem(id++, name);
    });
    if (sounds.getNumItems() > 0) presets_.getRootMenu()->addSubMenu(family, sounds);
    addAndMakeVisible(content_);
    content_.setBounds(0, 0, kDesignWidth, kDesignHeight);
    presets_.setName("Factory preset");
    presets_.setTitle("Preset");
    presets_.setTooltip("Choose a factory clap across eight club and trance styles.");
    presets_.setTextWhenNothingSelected("Custom sound");
    presets_.onChange = [this] {
        if (presets_.getSelectedId() > 0) {
            processor_.selectPreset(presets_.getSelectedId() - 1);
            waveform_.refresh();
            setBrowserVisible(false);
        }
    };
    content_.addAndMakeVisible(presets_);
    midiCc_.bind(presets_, params::kPreset);
    previous_.setTooltip("Previous preset");
    next_.setTooltip("Next preset");
    audition_.setTooltip("Play the current sound at C3.");
    previous_.setTitle("Previous preset");
    next_.setTitle("Next preset");
    audition_.setTitle("Audition C3");
    previous_.onClick = [this] { stepPreset(-1); };
    next_.onClick = [this] { stepPreset(1); };
    audition_.onClick = [this] { processor_.triggerAudition(); };
    lock_.setButtonText("Lock in");
    lock_.setClickingTogglesState(true);
    lock_.setTitle("Lock in");
    lock_.setTooltip("Render this hit and play that recording until you unlock.");
    lock_.setColour(juce::TextButton::buttonColourId, theme::surface);
    lock_.setColour(juce::TextButton::buttonOnColourId, theme::violet);
    lock_.setColour(juce::TextButton::textColourOnId, theme::paper);
    lockAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        processor_.parameters, params::kLockIn, lock_);
    audition_.setColour(juce::TextButton::buttonColourId, theme::apricot);
    audition_.setColour(juce::TextButton::textColourOffId, theme::plot);
    for (juce::Button* button : { static_cast<juce::Button*>(&previous_),
                                   static_cast<juce::Button*>(&next_),
                                   static_cast<juce::Button*>(&audition_) })
        content_.addAndMakeVisible(*button);
    content_.addAndMakeVisible(lock_);
    midiCc_.bind(lock_, params::kLockIn);
    content_.addAndMakeVisible(hitLight_);
    content_.addAndMakeVisible(meter_);

    suite_.onUndo = [this] { processor_.undo(); refreshChrome(); };
    suite_.onRedo = [this] { processor_.redo(); refreshChrome(); };
    suite_.onShowA = [this] { if (processor_.isAbSlotB()) { processor_.toggleAb(); refreshChrome(); } };
    suite_.onShowB = [this] { if (!processor_.isAbSlotB()) { processor_.toggleAb(); refreshChrome(); } };
    suite_.onCopyAToB = [this] { processor_.copyAbAToB(); refreshChrome(); };
    suite_.onCopyBToA = [this] { processor_.copyAbBToA(); refreshChrome(); };
    suite_.onPresets = [this] { showPresetBrowser(); };
    suite_.onPanic = [this] { processor_.triggerPanic(); };
    suite_.onLibrary = [this] { togglePatchLibrary(); };
    suite_.onSettings = [this] { toggleExtendedSettings(); };
    suite_.onDragWav = [this] {
        auto stem = suite::UserPresetStore::sanitise(processor_.presetName());
        stem = stem.replaceCharacters("\\/:*?\"<>|", "_________");
        if (stem.isEmpty()) stem = "openClapper";
        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("Alan Marcero").getChildFile("openClapper").getChildFile(stem + ".wav");
        return processor_.renderHitWav(file);
    };
    content_.addAndMakeVisible(suite_);

    browser_.setPalette({
        theme::paper, theme::surface, theme::ink, theme::secondary, theme::edge, theme::violet, theme::selected
    });
    browser_.onFactoryPreset = [this](int index) {
        processor_.selectPreset(index);
        refreshChrome();
    };
    browser_.onUserPreset = [this](const juce::String& name) {
        processor_.loadUserPreset(name);
        refreshChrome();
    };
    browser_.onSave = [this](const juce::String& name) { return processor_.saveUserPreset(name); };
    browser_.onRename = [this](const juce::String& from, const juce::String& to) {
        return processor_.renameUserPreset(from, to);
    };
    browser_.onDelete = [this](const juce::String& name) { return processor_.deleteUserPreset(name); };
    browser_.setVisible(false);
    content_.addChildComponent(browser_);

    constexpr std::array names{ "Clap", "Layers", "Effects", "MIDI" };
    for (size_t i = 0; i < tabs_.size(); ++i) {
        pages_[i] = std::make_unique<ui::ControlPage>(processor_.parameters, static_cast<ui::Page>(i));
        content_.addChildComponent(*pages_[i]);
        tabs_[i].setComponentID("tab_" + juce::String(i));
        tabs_[i].setButtonText(names[i]);
        tabs_[i].setTitle(names[i]);
        tabs_[i].setTooltip("Open the " + juce::String(names[i]) + " page.");
        tabs_[i].onClick = [this, i] { setPage(static_cast<int>(i)); };
        content_.addAndMakeVisible(tabs_[i]);
    }
    content_.addAndMakeVisible(waveform_);
    suite::ToolbarTheme barTheme;
    barTheme.bg = theme::surface;
    barTheme.surface = theme::paper;
    barTheme.border = theme::edge;
    barTheme.ink = theme::ink;
    barTheme.muted = theme::secondary;
    barTheme.accent = theme::violet;
    barTheme.ok = theme::violet;
    barTheme.warn = theme::apricot;
    hoverInfoBar_.setTheme(barTheme);
    hoverInfoBar_.setComponentID("hoverInfoBar");
    hoverInfoBar_.setVisible(processor_.extendedSettings().hoverBarEnabled);
    content_.addAndMakeVisible(hoverInfoBar_);
    setLookAndFeel(&look_);
    setWantsKeyboardFocus(processor_.extendedSettings().qwertyCaptureEnabled);
    // Older sessions saved free-aspect sizes. The smaller ratio keeps the whole editor on screen.
    const float savedScale = std::min(static_cast<float>(processor_.editorWidth()) / kDesignWidth,
                                      static_cast<float>(processor_.editorHeight()) / kDesignHeight);
    const float scale = juce::jlimit(kMinScale, kMaxScale, savedScale > 0.0f ? savedScale : 1.0f);
    setResizable(true, true);
    setResizeLimits(juce::roundToInt(kDesignWidth * kMinScale), juce::roundToInt(kDesignHeight * kMinScale),
                    juce::roundToInt(kDesignWidth * kMaxScale), juce::roundToInt(kDesignHeight * kMaxScale));
    getConstrainer()->setFixedAspectRatio(static_cast<double>(kDesignWidth) / kDesignHeight);
    setSize(juce::roundToInt(kDesignWidth * scale), juce::roundToInt(kDesignHeight * scale));
    presets_.setText(processor_.presetDisplayName(), juce::dontSendNotification);
    setPage(0);
    startTimerHz(24);
}

OpenClapperEditor::~OpenClapperEditor() {
    stopTimer();
    juce::PopupMenu::dismissAllActiveMenus();
    setLookAndFeel(nullptr);
}

void OpenClapperEditor::stepPreset(int delta) {
    const int size = presets_.getNumItems();
    const int current = processor_.getSelectedPresetIndex();
    const int next = current < 0 ? (delta > 0 ? 0 : size - 1) : (current + delta + size) % size;
    processor_.selectPreset(next);
    refreshChrome();
}

void OpenClapperEditor::refreshChrome() {
    presets_.setText(processor_.presetDisplayName(), juce::dontSendNotification);
    suite_.setAbSlotB(processor_.isAbSlotB());
    suite_.setUndoEnabled(processor_.canUndo(), processor_.canRedo());
    waveform_.refresh();
    repaint();
}

void OpenClapperEditor::setBrowserVisible(bool visible) {
    browser_.setVisible(visible);
    suite_.setPresetsOpen(visible);
    if (visible) browser_.toFront(false);
}

void OpenClapperEditor::showPresetBrowser() {
    if (patchBrowser_ != nullptr) patchBrowser_->setVisible(false);
    if (settingsDialog_ != nullptr) settingsDialog_->setVisible(false);
    const bool opening = !browser_.isVisible();
    if (opening) {
        browser_.reload();
        const auto user = processor_.userPresetName();
        if (user.isNotEmpty()) {
            browser_.selectPreset(user, false);
        } else if (processor_.getSelectedPresetIndex() >= 0) {
            browser_.selectPreset(processor_.presetName(), true);
        }
    }
    setBrowserVisible(opening);
    resized();
}

void OpenClapperEditor::setPage(int index) {
    setBrowserVisible(false);
    page_ = index;
    for (size_t i = 0; i < tabs_.size(); ++i) {
        const bool active = static_cast<int>(i) == index;
        pages_[i]->setVisible(active);
        tabs_[i].setToggleState(active, juce::dontSendNotification);
    }
    waveform_.setVisible(page_ == 0);
    if (page_ == 0) waveform_.refresh();
    resized();
}

bool OpenClapperEditor::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible() && patchBrowser_->clearSearchIfNotEmpty())
            return true;
        if (browser_.isVisible() && browser_.clearSearchIfNotEmpty())
            return true;
        bool closed = false;
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) { patchBrowser_->setVisible(false); closed = true; }
        if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) { settingsDialog_->setVisible(false); closed = true; }
        if (browser_.isVisible()) { setBrowserVisible(false); closed = true; }
        if (closed) {
            resized();
            return true;
        }
    }
    if (hasActiveTextEditor(*this)) return false;
    const auto mods = key.getModifiers();
    const auto code = key.getKeyCode();
    if (mods.isCommandDown() && (code == 'Z' || code == 'z')) {
        if (mods.isShiftDown()) processor_.redo();
        else processor_.undo();
        refreshChrome();
        return true;
    }
    return false;
}

bool OpenClapperEditor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& path : files) {
        const auto ext = juce::File(path).getFileExtension().toLowerCase();
        if (ext == ".xml" || ext == ".oclpreset" || ext == ".fxp" || ext == ".zip") return true;
    }
    return false;
}

void OpenClapperEditor::filesDropped(const juce::StringArray& files, int, int) {
    for (const auto& path : files) {
        if (processor_.importPatchFile(juce::File(path))) {
            refreshChrome();
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        }
    }
}

void OpenClapperEditor::updateHoverInfo() {
    if (!hoverInfoBar_.isVisible()) return;
    if (processor_.midiCc.isLearning()) {
        hoverInfoBar_.setInfo(processor_.midiCc.learningDisplayName(), {}, -1, false, true,
                              "Listening for incoming MIDI CC (Esc or click banner to cancel)");
        return;
    }
    auto* under = juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse();
    if (under == nullptr || !isParentOf(under)) {
        hoverInfoBar_.clearInfo();
        return;
    }
    for (auto* c = under; c != nullptr && c != this; c = c->getParentComponent()) {
        const auto id = c->getComponentID();
        if (auto* param = processor_.parameters.getParameter(id)) {
            const float val = processor_.midiCc.valueFor(id);
            const auto formatted = param->getText(param->convertTo0to1(val), 48);
            const int cc = processor_.midiCc.assignment(id);
            const bool locked = processor_.isParamLocked(id);
            const bool learning = processor_.midiCc.isLearning(id);
            juce::String tip;
            if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(c)) tip = tc->getTooltip();
            hoverInfoBar_.setInfo(param->getName(64), formatted, cc, locked, learning, tip);
            return;
        }
        if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(c); tc != nullptr && tc->getTooltip().isNotEmpty()) {
            const auto title = c->getTitle().isNotEmpty() ? c->getTitle() : c->getName();
            hoverInfoBar_.setInfo(title, {}, -1, false, false, tc->getTooltip());
            return;
        }
    }
    hoverInfoBar_.clearInfo();
}

void OpenClapperEditor::togglePatchLibrary() {
    setBrowserVisible(false);
    if (settingsDialog_ != nullptr) settingsDialog_->setVisible(false);
    if (patchBrowser_ == nullptr) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord& rec) {
            processor_.loadPatchRecord(rec);
            refreshChrome();
        };
        cb.onAutoAudition = [this] { processor_.triggerAudition(); };
        cb.onSavePatch = [this](const juce::String& name, const juce::String& bankId) {
            processor_.saveCurrentPatchToUserBank(name, bankId);
            refreshChrome();
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onSavePatchAs = cb.onSavePatch;
        cb.onRevertPatch = [this] { processor_.revertToSavedPatch(); refreshChrome(); };
        cb.onInitPatch = [this] { processor_.initDefaultPatch(); refreshChrome(); };
        cb.onMutatePatch = [this](float amt) { processor_.mutateCurrentPatch(amt); refreshChrome(); };
        cb.onCopyPatch = [this] { processor_.copyPatchToClipboard(); };
        cb.onPastePatch = [this] { processor_.pastePatchFromClipboard(); refreshChrome(); };
        cb.onImportFiles = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>("Import openClapper Presets / Pack", juce::File(), "*.xml;*.oclpreset;*.fxp;*.zip");
            const juce::Component::SafePointer<OpenClapperEditor> safeThis(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::canSelectMultipleItems,
                [safeThis](const juce::FileChooser& fc) {
                    if (safeThis == nullptr) return;
                    std::ranges::for_each(fc.getResults(), [safeThis](const juce::File& f) {
                        safeThis->processor_.importPatchFile(f);
                    });
                    safeThis->refreshChrome();
                    if (safeThis->patchBrowser_ != nullptr) safeThis->patchBrowser_->reload();
                });
        };
        cb.onExportZip = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>("Export openClapper Patch Pack (.zip)", juce::File(), "*.zip");
            const juce::Component::SafePointer<OpenClapperEditor> safeThis(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safeThis](const juce::FileChooser& fc) {
                    if (safeThis == nullptr) return;
                    const auto dest = fc.getResult();
                    if (dest != juce::File()) safeThis->processor_.exportPatchPackZip(dest);
                });
        };
        cb.onCreateUserBank = [this](const juce::String& n) {
            processor_.createUserPatchBank(n);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onRenameUserBank = [this](const juce::String& id, const juce::String& n) {
            processor_.renameUserPatchBank(id, n);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onDuplicateUserBank = [this](const juce::String& id) {
            processor_.duplicateUserPatchBank(id);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onDeleteUserBank = [this](const juce::String& id) {
            processor_.deleteUserPatchBank(id);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onClose = [this] { resized(); };
        patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(processor_.patchManager(), std::move(cb));
        patchBrowser_->setComponentID("patchLibraryOverlay");
        content_.addChildComponent(*patchBrowser_);
    }
    const bool show = !patchBrowser_->isVisible();
    if (show) {
        processor_.refreshPatchBanks();
        patchBrowser_->reload();
    }
    patchBrowser_->setVisible(show);
    if (show) patchBrowser_->toFront(true);
    resized();
}

void OpenClapperEditor::toggleExtendedSettings() {
    setBrowserVisible(false);
    if (patchBrowser_ != nullptr) patchBrowser_->setVisible(false);
    if (settingsDialog_ == nullptr) {
        suite::HardwareRomInfo hw;
        hw.isHardwareEmulator = false;
        suite::ExtendedSettingsDialog::Callbacks cb;
        cb.onSettingsChanged = [this](const suite::ExtendedSettings& s) {
            processor_.applyExtendedSettings(s);
            setWantsKeyboardFocus(s.qwertyCaptureEnabled);
            hoverInfoBar_.setVisible(s.hoverBarEnabled);
            resized();
        };
        cb.onSaveCcProfile = [this](const juce::File& f) { processor_.midiCc.saveProfile(f); };
        cb.onLoadCcProfile = [this](const juce::File& f) { processor_.midiCc.loadProfile(f); };
        cb.onSaveDefaults = [this] {
            processor_.extendedSettings().saveDefaults("openClapper");
        };
        cb.onClose = [this] { resized(); };
        // Hide the controls whose settings openClapper does not read.
        const suite::ExtendedSettingsCapabilities caps{ .showQuality = false, .showSafetyBuffer = false,
            .showTurboMidi = false, .showMulticore = false, .showOpenGl = false, .showAftertouch = false,
            .showMpe = false, .showMacros = false, .showTuningControls = false, .showVoiceControls = false,
            .showVoiceSpread = false, .showAuthenticDac = false, .showScrollWheel = false, .showTooltips = false,
            .showKeyboard = false, .showPostFxTab = false };
        settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
            processor_.extendedSettings(), &processor_.midiCc, &processor_.mtsClient(), hw, std::move(cb), "openClapper", caps);
        settingsDialog_->setComponentID("extendedSettingsOverlay");
        content_.addChildComponent(*settingsDialog_);
    }
    const bool show = !settingsDialog_->isVisible();
    settingsDialog_->setVisible(show);
    if (show) settingsDialog_->toFront(true);
    resized();
}

void OpenClapperEditor::timerCallback() {
    processor_.syncLatencyIfNeeded();
    processor_.servicePendingMidiProgram();
    midiCc_.refresh();
    updateHoverInfo();
    // setText repaints the box whenever no menu item matches, which is every edited name.
    const auto name = processor_.presetDisplayName();
    if (presets_.getText() != name) presets_.setText(name, juce::dontSendNotification);
    lock_.setButtonText(lock_.getToggleState() ? "Locked" : "Lock in");
    suite_.setAbSlotB(processor_.isAbSlotB());
    suite_.setUndoEnabled(processor_.canUndo(), processor_.canRedo());
    if (page_ == 0 && isShowing()) waveform_.refresh();
    meter_.update(processor_.displayPeak.exchange(0.0f), processor_.displayLimiterGain.exchange(1.0f),
                  ui::outputCeilingDb(processor_.parameters), juce::Time::getMillisecondCounter());
    hitLight_.update(processor_.displayTriggerCount.load(), processor_.displayDroppedCount.load());
    const int handTop = kHeaderHeight + kSuiteHeight;
    content_.repaint(kDesignWidth - 180, handTop, 170, kNavHeight);
}

void OpenClapperEditor::paint(juce::Graphics& g) {
    g.fillAll(theme::paper);
    g.addTransform(content_.getTransform());
    const int chrome = kHeaderHeight + kSuiteHeight;
    g.setColour(theme::surface);
    g.fillRect(0, 0, kDesignWidth, chrome);
    g.setColour(theme::edge);
    g.drawHorizontalLine(chrome - 1, 0, static_cast<float>(kDesignWidth));
    g.setColour(theme::violet);
    constexpr std::array<int, 3> lengths{24, 39, 30};
    for (size_t i = 0; i < lengths.size(); ++i) {
        const float x = 21.0f + static_cast<float>(i) * 9.0f;
        const float h = static_cast<float>(lengths[i]);
        juce::Path stroke;
        stroke.startNewSubPath(x, 44.0f + h * 0.5f);
        stroke.lineTo(x + 9, 44.0f - h * 0.5f);
        g.strokePath(stroke, juce::PathStrokeType(5.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    g.setColour(theme::ink);
    g.setFont(juce::FontOptions(30.0f, juce::Font::bold));
    g.drawText("openClapper", 62, 11, 184, 40, juce::Justification::centredLeft);
    g.setColour(theme::secondary);
    g.setFont(juce::FontOptions(14.0f));
    g.drawText("Pitched clap synthesizer", 64, 47, 220, 22, juce::Justification::centredLeft);
    g.setColour(theme::ink.withAlpha(0.85f));
    g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
    g.drawText("Preset", presets_.getX(), 8, 280, 20, juce::Justification::centredLeft);

    const float beat = processor_.displayBeatPhase.load(std::memory_order_relaxed);
    const bool running = beat >= 0.0f;
    const float contact = running ? std::exp(-7.0f * std::min(beat, 1.0f - beat)) : 0.0f;
    const float centre = static_cast<float>(kDesignWidth - 56);
    const float handY = static_cast<float>(kHeaderHeight + kSuiteHeight + 30);
    if (hand_) {
        for (float side : {-1.0f, 1.0f}) {
            const auto transform = juce::AffineTransform::translation(-20, -22)
                .scaled(-side * 0.72f, 0.72f)
                .rotated(side * (0.18f + 0.26f * contact))
                .translated(centre + side * (19.0f - 10.0f * contact), handY);
            hand_->draw(g, running ? 1.0f : 0.6f, transform);
        }
    }
    g.setColour(theme::ink.withAlpha(0.85f));
    g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
    g.drawText(running ? juce::String(juce::roundToInt(processor_.displayBpm.load())) + " BPM" : "Stopped",
               kDesignWidth - 178, kHeaderHeight + kSuiteHeight + 11, 78, 38, juce::Justification::centredRight);
}

void OpenClapperEditor::resized() {
    processor_.setEditorSize(getWidth(), getHeight());
    const float scale = std::min(static_cast<float>(getWidth()) / kDesignWidth,
                                 static_cast<float>(getHeight()) / kDesignHeight);
    content_.setTransform(juce::AffineTransform::scale(scale).translated(
        (static_cast<float>(getWidth()) - kDesignWidth * scale) * 0.5f,
        (static_cast<float>(getHeight()) - kDesignHeight * scale) * 0.5f));
    auto area = content_.getLocalBounds().reduced(20, 0);
    auto header = area.removeFromTop(kHeaderHeight).withTrimmedTop(30).withHeight(38);
    header.removeFromLeft(280);
    audition_.setBounds(header.removeFromRight(140));
    header.removeFromRight(6);
    hitLight_.setBounds(header.removeFromRight(40));
    header.removeFromRight(6);
    next_.setBounds(header.removeFromRight(40).withSizeKeepingCentre(40, 40));
    header.removeFromRight(5);
    previous_.setBounds(header.removeFromRight(40).withSizeKeepingCentre(40, 40));
    header.removeFromRight(6);
    presets_.setBounds(header);

    auto suiteRow = area.removeFromTop(kSuiteHeight);
    lock_.setBounds(suiteRow.removeFromRight(110).reduced(0, 4));
    suiteRow.removeFromRight(6);
    suite_.setBounds(suiteRow);

    auto nav = area.removeFromTop(kNavHeight).reduced(0, 12);
    constexpr std::array widths{82, 95, 95, 82};
    for (size_t i = 0; i < tabs_.size(); ++i) {
        tabs_[i].setBounds(nav.removeFromLeft(widths[i]));
        nav.removeFromLeft(6);
    }
    meter_.setBounds(nav.getX() + 24, nav.getY(), 380, nav.getHeight());
    if (hoverInfoBar_.isVisible()) {
        hoverInfoBar_.setBounds(area.removeFromBottom(suite::HoverInfoBar::kBarHeight));
        area.removeFromBottom(4);
    } else {
        area.removeFromBottom(14);
    }
    if (page_ == 0) {
        waveform_.setBounds(area.removeFromTop(165));
        area.removeFromTop(8);
    }
    if (page_ >= 0 && page_ < static_cast<int>(pages_.size()) && pages_[static_cast<size_t>(page_)] != nullptr)
        pages_[static_cast<size_t>(page_)]->setBounds(area);

    if (browser_.isVisible()) {
        const int top = kHeaderHeight + kSuiteHeight + 8;
        browser_.setBounds(kDesignWidth - 450, top, 420, juce::jmin(440, kDesignHeight - top - 16));
        browser_.toFront(false);
    }
    if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) {
        const int top = kHeaderHeight + kSuiteHeight + 4;
        patchBrowser_->setBounds(20, top, kDesignWidth - 40, kDesignHeight - top - 24);
        patchBrowser_->toFront(false);
    }
    if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) {
        const int top = kHeaderHeight + kSuiteHeight + 4;
        settingsDialog_->setBounds(28, top, kDesignWidth - 56, kDesignHeight - top - 24);
        settingsDialog_->toFront(false);
    }
}
