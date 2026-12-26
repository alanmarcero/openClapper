#include "SuiteBar.h"

namespace suite {

SuiteBar::SuiteBar() {
    undo_.setTooltip("Undo the last parameter change. Shortcut: Cmd/Ctrl+Z.");
    redo_.setTooltip("Redo the last undone change. Shortcut: Shift+Cmd/Ctrl+Z.");
    a_.setTooltip("Hear slot A.");
    b_.setTooltip("Hear slot B.");
    aToB_.setTooltip("Copy slot A onto slot B.");
    bToA_.setTooltip("Copy slot B onto slot A.");
    presets_.setTooltip("Browse factory and user presets.");
    panic_.setTooltip("All Sound Off / MIDI Panic.");
    library_.setTooltip("Open multi-bank patch library, tags, playlists, and import/export.");
    settings_.setTooltip("Open Extended Settings (Audio, Zero-Latency, MIDI, Tuning, Interface).");
    undo_.setTitle("Undo");
    redo_.setTitle("Redo");
    a_.setTitle("Slot A");
    b_.setTitle("Slot B");
    aToB_.setTitle("Copy A to B");
    bToA_.setTitle("Copy B to A");
    presets_.setTitle("Presets");
    panic_.setTitle("MIDI Panic");
    library_.setTitle("Patch Library");
    settings_.setTitle("Extended Settings");
    drag_.setTitle("Drag WAV");
    a_.setClickingTogglesState(false);
    b_.setClickingTogglesState(false);
    undo_.onClick = [this] { if (onUndo) onUndo(); };
    redo_.onClick = [this] { if (onRedo) onRedo(); };
    a_.onClick = [this] { if (onShowA) onShowA(); };
    b_.onClick = [this] { if (onShowB) onShowB(); };
    aToB_.onClick = [this] { if (onCopyAToB) onCopyAToB(); };
    bToA_.onClick = [this] { if (onCopyBToA) onCopyBToA(); };
    presets_.onClick = [this] { if (onPresets) onPresets(); };
    panic_.onClick = [this] { if (onPanic) onPanic(); };
    library_.onClick = [this] { if (onLibrary) onLibrary(); };
    settings_.onClick = [this] { if (onSettings) onSettings(); };
    drag_.onPrepareFile = [this] { return onDragWav ? onDragWav() : juce::File(); };
    for (auto* button : { &undo_, &redo_, &a_, &b_, &aToB_, &bToA_, &presets_, &panic_, &library_, &settings_,
                          static_cast<MidiCcPopupGuard<juce::TextButton>*>(&drag_) })
        addAndMakeVisible(*button);
    setAbSlotB(false);
    setUndoEnabled(false, false);
}

void SuiteBar::setAbSlotB(bool editingB) {
    a_.setToggleState(!editingB, juce::dontSendNotification);
    b_.setToggleState(editingB, juce::dontSendNotification);
}

void SuiteBar::setUndoEnabled(bool canUndo, bool canRedo) {
    undo_.setEnabled(canUndo);
    redo_.setEnabled(canRedo);
}

void SuiteBar::setPresetsOpen(bool open) {
    presets_.setToggleState(open, juce::dontSendNotification);
}

void SuiteBar::resized() {
    auto area = getLocalBounds();
    auto takeLeft = [&](juce::Component& component, int width) {
        component.setBounds(area.removeFromLeft(width).reduced(0, 4));
        area.removeFromLeft(6);
    };
    takeLeft(undo_, 70);
    takeLeft(redo_, 70);
    area.removeFromLeft(6);
    takeLeft(a_, 46);
    takeLeft(b_, 46);
    area.removeFromLeft(6);
    takeLeft(aToB_, 74);
    takeLeft(bToA_, 74);
    auto takeRight = [&](juce::Component& component, int width) {
        component.setBounds(area.removeFromRight(width).reduced(0, 4));
        area.removeFromRight(6);
    };
    takeRight(drag_, 106);
    takeRight(presets_, 86);
    takeRight(library_, 74);
    takeRight(settings_, 68);
    panic_.setBounds(area.removeFromRight(64).reduced(0, 4));
}

} // namespace suite
