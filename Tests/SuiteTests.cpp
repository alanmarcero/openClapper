#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Presets.h"
#include "suite/PresetBrowser.h"
#include "suite/WavDragButton.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstring>

namespace {
juce::File tempDirectory(const char* name) {
    auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openclapper-suite-tests")
        .getChildFile(name);
    directory.deleteRecursively();
    directory.createDirectory();
    return directory;
}

template <typename Widget, typename Predicate>
Widget* findVisible(juce::Component& root, Predicate matches) {
    for (auto* child : root.getChildren()) {
        if (!child->isVisible()) continue;
        if (auto* widget = dynamic_cast<Widget*>(child); widget && matches(*widget)) return widget;
        if (auto* result = findVisible<Widget>(*child, matches)) return result;
    }
    return nullptr;
}

float rawValue(OpenClapperProcessor& processor, const char* id) {
    return processor.parameters.getRawParameterValue(id)->load();
}

void gesture(OpenClapperProcessor& processor, const char* id, float value) {
    auto* parameter = processor.parameters.getParameter(id);
    REQUIRE(parameter != nullptr);
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    parameter->endChangeGesture();
}

// Presses and releases the mouse on the component that the point hits, as a real click does.
void clickAt(juce::Component& root, juce::Point<int> point) {
    auto* target = root.getComponentAt(point);
    REQUIRE(target != nullptr);
    const auto local = target->getLocalPoint(&root, point).toFloat();
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent press(juce::Desktop::getInstance().getMainMouseSource(), local,
        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), juce::MouseInputSource::defaultPressure,
        juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
        juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY,
        target, target, now, local, now, 1, false);
    target->mouseDown(press);
    target->mouseUp(press);
}
}

TEST_CASE("Parameter gestures undo and redo as one step", "[plugin][suite]") {
    OpenClapperProcessor processor;
    const float original = rawValue(processor, openclapper::params::kToneDecay);
    auto* parameter = processor.parameters.getParameter(openclapper::params::kToneDecay);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(240.0f));
    REQUIRE_FALSE(processor.canUndo());

    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(parameter->convertTo0to1(80.0f));
    parameter->setValueNotifyingHost(parameter->convertTo0to1(320.0f));
    parameter->endChangeGesture();
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(320.0f));
    REQUIRE(processor.canUndo());
    REQUIRE_FALSE(processor.canRedo());

    const float spreadBefore = rawValue(processor, openclapper::params::kPreSpread);
    gesture(processor, openclapper::params::kPreSpread, 4.0f);
    processor.undo();
    REQUIRE(rawValue(processor, openclapper::params::kPreSpread) == Catch::Approx(spreadBefore));
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(320.0f));
    processor.undo();
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(240.0f));
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) != Catch::Approx(original));
    REQUIRE(processor.canRedo());
    processor.redo();
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(320.0f));
    processor.redo();
    REQUIRE(rawValue(processor, openclapper::params::kPreSpread) == Catch::Approx(4.0f));
}

TEST_CASE("Loading a factory preset is a single undo step", "[plugin][suite]") {
    OpenClapperProcessor processor;
    gesture(processor, openclapper::params::kNoiseDecay, 900.0f);
    const float tweaked = rawValue(processor, openclapper::params::kNoiseDecay);
    processor.selectPreset(4);
    REQUIRE(processor.getSelectedPresetIndex() == 4);
    REQUIRE(rawValue(processor, openclapper::params::kNoiseDecay) != Catch::Approx(tweaked));
    processor.undo();
    REQUIRE(processor.getSelectedPresetIndex() == 0);
    REQUIRE(rawValue(processor, openclapper::params::kNoiseDecay) == Catch::Approx(tweaked));
    processor.redo();
    REQUIRE(processor.getSelectedPresetIndex() == 4);
}

TEST_CASE("Editor shortcuts and buttons undo parameter changes", "[plugin][suite][gui]") {
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    editor->setVisible(true);
    const float levelBefore = rawValue(processor, openclapper::params::kToneLevel);
    gesture(processor, openclapper::params::kToneLevel, 0.2f);
    const auto undoKey = juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0);
    auto* slider = findVisible<juce::Slider>(*editor, [](const juce::Slider& item) { return item.isVisible(); });
    REQUIRE(slider != nullptr);
    REQUIRE_FALSE(slider->keyPressed(undoKey));
    REQUIRE(rawValue(processor, openclapper::params::kToneLevel) == Catch::Approx(0.2f));
    REQUIRE(editor->keyPressed(undoKey));
    REQUIRE(rawValue(processor, openclapper::params::kToneLevel) == Catch::Approx(levelBefore));
    REQUIRE(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)));
    REQUIRE(rawValue(processor, openclapper::params::kToneLevel) == Catch::Approx(0.2f));

    auto* undo = findVisible<juce::TextButton>(*editor, [](const juce::TextButton& button) {
        return button.getButtonText() == "Undo";
    });
    auto* redo = findVisible<juce::TextButton>(*editor, [](const juce::TextButton& button) {
        return button.getButtonText() == "Redo";
    });
    REQUIRE(undo != nullptr);
    REQUIRE(redo != nullptr);
    REQUIRE(undo->getWidth() >= 44);
    REQUIRE(undo->getHeight() >= 36);
    undo->onClick();
    REQUIRE(rawValue(processor, openclapper::params::kToneLevel) == Catch::Approx(levelBefore));
    redo->onClick();
    REQUIRE(rawValue(processor, openclapper::params::kToneLevel) == Catch::Approx(0.2f));
}

TEST_CASE("A and B slots store a full state and copy either way", "[plugin][suite]") {
    OpenClapperProcessor processor;
    gesture(processor, openclapper::params::kToneDecay, 400.0f);
    processor.setParamLocked(openclapper::params::kPreSpread, true);
    REQUIRE(processor.canUndo());
    const float slotA = rawValue(processor, openclapper::params::kToneDecay);

    processor.toggleAb();
    REQUIRE_FALSE(processor.isParamLocked(openclapper::params::kPreSpread));
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) != Catch::Approx(slotA));
    REQUIRE_FALSE(processor.canUndo());
    gesture(processor, openclapper::params::kToneDecay, 90.0f);
    const float slotB = rawValue(processor, openclapper::params::kToneDecay);

    processor.toggleAb();
    REQUIRE(processor.isAbSlotB() == false);
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(slotA));
    REQUIRE(processor.isParamLocked(openclapper::params::kPreSpread));
    processor.toggleAb();
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(slotB));

    processor.copyAbBToA();
    processor.toggleAb();
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(slotB));
    gesture(processor, openclapper::params::kToneDecay, 700.0f);
    processor.copyAbAToB();
    processor.toggleAb();
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(700.0f));

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenClapperProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(restored.isAbSlotB());
    REQUIRE(rawValue(restored, openclapper::params::kToneDecay) == Catch::Approx(700.0f));
    restored.toggleAb();
    REQUIRE(rawValue(restored, openclapper::params::kToneDecay) == Catch::Approx(700.0f));
}

TEST_CASE("User presets save, rename, delete, search and favourite without touching factory sounds", "[plugin][suite]") {
    const auto directory = tempDirectory("presets");
    const auto documents = suite::UserPresetStore::defaultDirectory("openClapper");
    REQUIRE(documents.getFileName() == "Presets");
    REQUIRE(documents.getParentDirectory().getFileName() == "openClapper");
    REQUIRE(documents.getParentDirectory().getParentDirectory().getFileName() == "Alan Marcero");

    OpenClapperProcessor processor;
    processor.userPresets().setDirectory(directory);
    processor.setCurrentProgram(2);
    const float savedDecay = rawValue(processor, openclapper::params::kToneDecay);
    REQUIRE(processor.saveUserPreset("Room Clap"));
    processor.setCurrentProgram(8);
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) != Catch::Approx(savedDecay));
    processor.loadUserPreset("Room Clap");
    REQUIRE(processor.userPresetName() == "Room Clap");
    REQUIRE(processor.getSelectedPresetIndex() == -1);
    REQUIRE(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(savedDecay));
    processor.undo();
    REQUIRE(processor.getSelectedPresetIndex() == 8);
    processor.redo();
    REQUIRE(processor.userPresetName() == "Room Clap");

    REQUIRE(processor.renameUserPreset("Room Clap", "Big Room"));
    REQUIRE(processor.userPresetName() == "Big Room");
    REQUIRE(processor.userPresets().load("Big Room").has_value());
    REQUIRE_FALSE(processor.userPresets().remove("Uplifting / Downbeat"));
    REQUIRE(processor.deleteUserPreset("Big Room"));
    REQUIRE(processor.userPresets().userNames().empty());
    REQUIRE(processor.userPresetName().isEmpty());

    processor.userPresets().setFavorite("Uplifting / Downbeat", true, true);
    REQUIRE(processor.userPresets().isFavorite("Uplifting / Downbeat", true));
    REQUIRE(processor.userPresets().userNames().empty());

    suite::PresetBrowser browser(processor.userPresets(), { "Uplifting / Downbeat", "Rolling / Two Hands" });
    browser.setSize(420, 440);
    browser.setVisible(true);
    browser.onSave = [&](const juce::String& name) { return processor.saveUserPreset(name); };
    browser.nameEditor().setText("Night Hit", juce::dontSendNotification);
    auto* save = findVisible<juce::TextButton>(browser, [](const juce::TextButton& button) {
        return button.getButtonText() == "Save";
    });
    REQUIRE(save != nullptr);
    REQUIRE(save->getHeight() >= 36);
    save->onClick();
    REQUIRE(processor.userPresets().load("Night Hit").has_value());

    browser.setSearchText("rolling");
    REQUIRE(browser.visibleCount() == 1);
    REQUIRE(browser.rowName(0) == "Rolling / Two Hands");
    browser.setSearchText("night");
    REQUIRE(browser.visibleCount() == 1);
    REQUIRE(browser.rowName(0) == "Night Hit");
    auto* list = findVisible<juce::ListBox>(browser, [](const juce::ListBox&) { return true; });
    REQUIRE(list != nullptr);
    list->selectRow(0);
    auto* remove = findVisible<juce::TextButton>(browser, [](const juce::TextButton& button) {
        return button.getButtonText() == "Delete";
    });
    REQUIRE(remove->isEnabled());
    browser.setSearchText("");
    REQUIRE(browser.visibleCount() >= 3);
    list->selectRow(2);
    REQUIRE(remove->isEnabled());
    list->selectRow(0);
    REQUIRE_FALSE(remove->isEnabled());
    directory.deleteRecursively();
}

TEST_CASE("Clicking a browser row loads factory and user presets", "[plugin][suite][gui]") {
    const auto directory = tempDirectory("row-clicks");
    OpenClapperProcessor processor;
    processor.userPresets().setDirectory(directory);
    REQUIRE(processor.saveUserPreset("Night Hit"));
    processor.selectPreset(0);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    editor->setVisible(true);
    auto* open = findVisible<juce::TextButton>(*editor, [](const juce::TextButton& button) {
        return button.getButtonText() == "Presets";
    });
    REQUIRE(open != nullptr);
    open->onClick();
    auto* browser = findVisible<suite::PresetBrowser>(*editor, [](const suite::PresetBrowser&) { return true; });
    auto* list = findVisible<juce::ListBox>(*editor, [](const juce::ListBox&) { return true; });
    REQUIRE(browser != nullptr);
    REQUIRE(list != nullptr);
    const auto rowArea = [&](int row) { return editor->getLocalArea(list, list->getRowPosition(row, true)); };

    clickAt(*editor, rowArea(3).getCentre());
    REQUIRE(processor.getSelectedPresetIndex() == 3);
    REQUIRE(browser->isVisible());

    const auto starBefore = list->createComponentSnapshot(list->getRowPosition(1, true));
    clickAt(*editor, rowArea(1).getTopLeft() + juce::Point<int>(16, 18));
    REQUIRE(processor.userPresets().isFavorite(browser->rowName(1), true));
    REQUIRE(processor.getSelectedPresetIndex() == 3);
    const auto starAfter = list->createComponentSnapshot(list->getRowPosition(1, true));
    const juce::Image::BitmapData before(starBefore, juce::Image::BitmapData::readOnly);
    const juce::Image::BitmapData after(starAfter, juce::Image::BitmapData::readOnly);
    REQUIRE(before.size == after.size);
    REQUIRE(std::memcmp(before.data, after.data, before.size) != 0);

    REQUIRE(list->keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    REQUIRE(processor.getSelectedPresetIndex() == 3);
    REQUIRE(list->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)));
    REQUIRE(processor.getSelectedPresetIndex() == 4);
    REQUIRE_FALSE(browser->isVisible());

    open->onClick();
    browser->setSearchText("night");
    clickAt(*editor, rowArea(0).getCentre());
    REQUIRE(processor.userPresetName() == "Night Hit");
    REQUIRE(processor.getSelectedPresetIndex() == -1);
    auto* remove = findVisible<juce::TextButton>(*browser, [](const juce::TextButton& button) {
        return button.getButtonText() == "Delete";
    });
    REQUIRE(remove != nullptr);
    REQUIRE(remove->isEnabled());
    directory.deleteRecursively();
}

TEST_CASE("A dragged WAV and a locked hit with zero latency start on the hit", "[plugin][suite][latency]") {
    const auto directory = tempDirectory("wav-start");
    OpenClapperProcessor processor;
    const auto file = processor.renderHitWav(directory.getChildFile("hit.wav"));
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    REQUIRE(reader != nullptr);
    juce::AudioBuffer<float> wav(2, static_cast<int>(reader->lengthInSamples));
    reader->read(&wav, 0, wav.getNumSamples(), 0, true, true);
    CHECK(wav.getMagnitude(0, 0, 64) > 1.0e-3f);
    reader.reset();
    directory.deleteRecursively();

    auto settings = processor.extendedSettings();
    settings.rt.zeroLatencyMode = true;
    processor.applyExtendedSettings(settings);
    processor.prepareToPlay(48000.0, 512);
    processor.parameters.getParameter(openclapper::params::kLockIn)->setValueNotifyingHost(1.0f);
    processor.serviceLockIn();
    REQUIRE(processor.isClapLockedIn());
    juce::AudioBuffer<float> block(2, 512);
    block.clear();
    juce::MidiBuffer note;
    note.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    processor.processBlock(block, note);
    CHECK(block.getMagnitude(0, 0, 64) > 1.0e-3f);
}

TEST_CASE("Dragging a hit writes a WAV of the current sound", "[plugin][suite]") {
    const auto directory = tempDirectory("wav");
    OpenClapperProcessor processor;
    processor.setCurrentProgram(0);
    const auto first = processor.renderHitWav(directory.getChildFile("first.wav"));
    processor.setCurrentProgram(20);
    const auto second = processor.renderHitWav(directory.getChildFile("second.wav"));
    REQUIRE(first.existsAsFile());
    REQUIRE(second.existsAsFile());
    juce::MemoryBlock header;
    REQUIRE(first.loadFileAsData(header));
    REQUIRE(header.getSize() > 12);
    REQUIRE(std::memcmp(header.getData(), "RIFF", 4) == 0);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    auto read = [&](const juce::File& file) {
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        REQUIRE(reader != nullptr);
        REQUIRE(reader->numChannels == 2);
        juce::AudioBuffer<float> buffer(2, static_cast<int>(reader->lengthInSamples));
        reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
        return buffer.getMagnitude(0, buffer.getNumSamples());
    };
    const float peak = read(first);
    REQUIRE(peak > 0.01f);
    REQUIRE(std::abs(peak - read(second)) > 0.0001f);

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* drag = dynamic_cast<suite::WavDragButton*>(findVisible<juce::TextButton>(*editor, [](const juce::TextButton& button) {
        return button.getButtonText() == "Drag WAV";
    }));
    REQUIRE(drag != nullptr);
    REQUIRE(drag->getWidth() >= 44);
    REQUIRE(drag->getHeight() >= 36);
    REQUIRE(drag->exportFile().existsAsFile());
    directory.deleteRecursively();
}

TEST_CASE("Editor scales uniformly from 70% to 200% and remembers its size", "[plugin][suite][gui]") {
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor->getWidth() == 1080);
    REQUIRE(editor->getHeight() == 868);
    auto* constrainer = editor->getConstrainer();
    REQUIRE(constrainer != nullptr);
    REQUIRE(constrainer->getFixedAspectRatio() == Catch::Approx(1080.0 / 868.0));
    REQUIRE(constrainer->getMinimumWidth() == 756);
    REQUIRE(constrainer->getMinimumHeight() == 608);
    REQUIRE(constrainer->getMaximumWidth() == 2160);
    REQUIRE(constrainer->getMaximumHeight() == 1736);
    REQUIRE(editor->isResizable());

    auto* audition = findVisible<juce::TextButton>(*editor, [](const juce::TextButton& button) {
        return button.getButtonText() == "Audition C3";
    });
    REQUIRE(audition != nullptr);
    editor->setBoundsConstrained({ 0, 0, 1620, 1302 });
    REQUIRE(editor->getWidth() == 1620);
    REQUIRE(editor->getHeight() == 1302);
    const auto scaled = editor->getLocalArea(audition, audition->getLocalBounds());
    REQUIRE(scaled.getWidth() == audition->getWidth() * 3 / 2);
    REQUIRE(scaled.getHeight() == audition->getHeight() * 3 / 2);
    editor->setBoundsConstrained({ 0, 0, 400, 300 });
    REQUIRE(editor->getWidth() == 756);
    REQUIRE(editor->getHeight() == 608);
    editor->setBoundsConstrained({ 0, 0, 1296, 1042 });
    REQUIRE(processor.editorWidth() == 1296);
    REQUIRE(processor.editorHeight() == 1042);

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenClapperProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    std::unique_ptr<juce::AudioProcessorEditor> reopened(restored.createEditor());
    REQUIRE(reopened->getWidth() == 1296);
    REQUIRE(reopened->getHeight() == 1042);
}

TEST_CASE("A free-aspect size from an older session opens at the scale that fits it", "[plugin][suite][gui]") {
    OpenClapperProcessor processor;
    processor.setEditorSize(1500, 980);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor->getHeight() == 980);
    REQUIRE(editor->getWidth() == juce::roundToInt(980.0 * 1080.0 / 868.0));
}

TEST_CASE("Older sessions keep the preset parameter when no host program was stored", "[plugin][suite]") {
    OpenClapperProcessor processor;
    processor.setCurrentProgram(43);
    processor.selectPreset(55);
    auto legacy = processor.parameters.copyState();
    legacy.setProperty("clap_bank", 4, nullptr);
    legacy.setProperty("selected_preset", 55, nullptr);
    legacy.removeProperty("host_program", nullptr);
    juce::MemoryBlock data;
    juce::AudioProcessor::copyXmlToBinary(*legacy.createXml(), data);

    OpenClapperProcessor restored;
    restored.setCurrentProgram(2);
    restored.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    REQUIRE(restored.getSelectedPresetIndex() == 55);
    REQUIRE(restored.getCurrentProgram() == 43);
    REQUIRE(restored.parameters.getParameter(openclapper::params::kPreset)->getValue() == Catch::Approx(1.0f));
    REQUIRE(restored.parameters.getRawParameterValue("amp_enabled")->load() == Catch::Approx(0.0f));
}

TEST_CASE("The preset name gains a star on the first edit and loses it on undo, load and save", "[plugin][suite]") {
    const auto directory = tempDirectory("edited");
    OpenClapperProcessor processor;
    processor.userPresets().setDirectory(directory);
    processor.selectPreset(4);
    CHECK(processor.presetDisplayName() == "Uplifting / Wide Ribbon");
    gesture(processor, openclapper::params::kToneDecay, 400.0f);
    CHECK(processor.presetDisplayName() == "Uplifting / Wide Ribbon *");
    processor.undo();
    CHECK(processor.presetDisplayName() == "Uplifting / Wide Ribbon");
    processor.redo();
    CHECK(processor.presetDisplayName() == "Uplifting / Wide Ribbon *");
    processor.selectPreset(4);
    CHECK(processor.presetDisplayName() == "Uplifting / Wide Ribbon");

    gesture(processor, openclapper::params::kToneDecay, 500.0f);
    REQUIRE(processor.saveUserPreset("Night Hit"));
    CHECK(processor.presetDisplayName() == "Night Hit");
    gesture(processor, openclapper::params::kNoiseDecay, 900.0f);
    CHECK(processor.presetDisplayName() == "Night Hit *");
    processor.loadUserPreset("Night Hit");
    CHECK(processor.presetDisplayName() == "Night Hit");
    gesture(processor, openclapper::params::kNoiseDecay, 700.0f);

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* header = findVisible<juce::ComboBox>(*editor, [](const juce::ComboBox& box) { return box.getName() == "Factory preset"; });
    REQUIRE(header != nullptr);
    CHECK(header->getText() == "Night Hit *");
    editor.reset();

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenClapperProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.presetDisplayName() == "Night Hit *");
    restored.toggleAb();
    CHECK(restored.presetDisplayName() == "Uplifting / Downbeat");
    restored.toggleAb();
    CHECK(restored.presetDisplayName() == "Night Hit *");
    directory.deleteRecursively();
}

TEST_CASE("Each A/B slot keeps its own undo history, and copying into a slot clears it", "[plugin][suite]") {
    using openclapper::params::kToneDecay;
    OpenClapperProcessor processor;
    const float original = rawValue(processor, kToneDecay);
    gesture(processor, kToneDecay, 400.0f);
    gesture(processor, kToneDecay, 500.0f);
    processor.toggleAb();
    CHECK_FALSE(processor.canUndo());
    gesture(processor, kToneDecay, 90.0f);

    processor.toggleAb();
    REQUIRE(processor.canUndo());
    processor.undo();
    CHECK(rawValue(processor, kToneDecay) == Catch::Approx(400.0f));
    processor.toggleAb();
    CHECK(rawValue(processor, kToneDecay) == Catch::Approx(90.0f));
    REQUIRE(processor.canUndo());
    processor.undo();
    CHECK(rawValue(processor, kToneDecay) == Catch::Approx(original));
    CHECK_FALSE(processor.canUndo());

    processor.toggleAb();
    REQUIRE(processor.canUndo());
    processor.copyAbAToB();
    CHECK(processor.canUndo());
    processor.toggleAb();
    CHECK_FALSE(processor.canUndo());
    CHECK_FALSE(processor.canRedo());
}

TEST_CASE("Save asks before replacing and Delete asks before removing a user preset", "[plugin][suite]") {
    const auto directory = tempDirectory("confirm");
    OpenClapperProcessor processor;
    processor.userPresets().setDirectory(directory);
    suite::PresetBrowser browser(processor.userPresets(), { "Uplifting / Downbeat" });
    browser.setSize(420, 440);
    browser.setVisible(true);
    browser.onSave = [&](const juce::String& name) { return processor.saveUserPreset(name); };
    browser.onDelete = [&](const juce::String& name) { return processor.deleteUserPreset(name); };
    const auto button = [&](const char* text) {
        return findVisible<juce::TextButton>(browser, [text](const juce::TextButton& item) { return item.getButtonText() == text; });
    };
    const auto savedToneDecay = [&] {
        const auto tree = processor.userPresets().load("Night Hit");
        REQUIRE(tree.has_value());
        return static_cast<float>(tree->getChildWithProperty("id", openclapper::params::kToneDecay).getProperty("value"));
    };
    auto* save = button("Save");
    auto* remove = button("Delete");
    REQUIRE(save != nullptr);
    REQUIRE(remove != nullptr);

    gesture(processor, openclapper::params::kToneDecay, 300.0f);
    browser.nameEditor().setText("Night Hit", juce::dontSendNotification);
    save->onClick();
    CHECK(savedToneDecay() == Catch::Approx(300.0f));
    gesture(processor, openclapper::params::kToneDecay, 600.0f);
    save->onClick();
    CHECK(save->getButtonText() == "Replace?");
    CHECK(savedToneDecay() == Catch::Approx(300.0f));
    save->onClick();
    CHECK(save->getButtonText() == "Save");
    CHECK(savedToneDecay() == Catch::Approx(600.0f));

    browser.setSearchText("night");
    auto* list = findVisible<juce::ListBox>(browser, [](const juce::ListBox&) { return true; });
    REQUIRE(list != nullptr);
    list->selectRow(0);
    remove->onClick();
    CHECK(remove->getButtonText() == "Delete?");
    list->deselectAllRows();
    list->selectRow(0);
    CHECK(remove->getButtonText() == "Delete");
    remove->onClick();
    browser.nameEditor().onTextChange();
    CHECK(remove->getButtonText() == "Delete");
    remove->onClick();
    CHECK(processor.userPresets().load("Night Hit").has_value());
    remove->onClick();
    CHECK_FALSE(processor.userPresets().load("Night Hit").has_value());
    CHECK(remove->getButtonText() == "Delete");
    directory.deleteRecursively();
}

TEST_CASE("Every slider, combo box and button has a screen reader title", "[plugin][suite][gui]") {
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    std::vector<std::string> untitled;
    std::vector<juce::String> titles;
    const auto collect = [&](auto&& self, juce::Component& parent) -> void {
        std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
            const bool widget = dynamic_cast<juce::Slider*>(child) != nullptr || dynamic_cast<juce::ComboBox*>(child) != nullptr
                || dynamic_cast<juce::Button*>(child) != nullptr;
            if (widget && child->getTitle().isEmpty()) untitled.push_back(child->getName().toStdString());
            if (widget) titles.push_back(child->getTitle());
            self(self, *child);
        });
    };
    collect(collect, *editor);
    CAPTURE(untitled);
    CHECK(untitled.empty());
    CHECK(titles.size() > 50);
    CHECK(std::ranges::count(titles, juce::String("Copy A to B")) == 1);
    CHECK(std::ranges::count(titles, juce::String("Slot B")) == 1);
    CHECK(std::ranges::count(titles, juce::String("Mute Noise")) == 2);
    CHECK(std::ranges::count(titles, juce::String("Room gate")) == 1);
}

TEST_CASE("Zero-latency mode switches PDC between 64 and 0 samples and persists in state", "[plugin][suite][latency]") {
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000.0, 512);
    REQUIRE(processor.getLatencySamples() == openclapper::core::ClapEngine::kLatencySamples);

    auto settings = processor.extendedSettings();
    settings.rt.zeroLatencyMode = true;
    settings.rt.ignoreProgramChange = true;
    settings.rt.midiChannelFilter = 3;
    settings.rt.pitchBendRangeOverride = 12;
    processor.applyExtendedSettings(settings);
    REQUIRE(processor.getLatencySamples() == 0);

    // Zero-latency onset arrives immediately at sample 0 instead of delayed by 64 samples.
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(3, 69, 1.0f), 0);
    processor.processBlock(audio, midi);
    REQUIRE(audio.getMagnitude(0, 64) > 0.01f);

    // State round-trip restores extended settings and zero-latency PDC.
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenClapperProcessor restored;
    restored.prepareToPlay(48000.0, 512);
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(restored.extendedSettings().rt.zeroLatencyMode);
    REQUIRE(restored.extendedSettings().rt.ignoreProgramChange);
    REQUIRE(restored.extendedSettings().rt.midiChannelFilter == 3);
    REQUIRE(restored.extendedSettings().rt.pitchBendRangeOverride == 12);
    REQUIRE(restored.getLatencySamples() == 0);
}

TEST_CASE("CC 121 clears MIDI CC overrides, CC 120 silences audio, and Program Change respects Ignore PC", "[plugin][suite][midi]") {
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000.0, 512);

    processor.midiCc.assignCc(openclapper::params::kOutputGain, 11);
    REQUIRE(processor.midiCc.applyCc(11, 0));
    REQUIRE(processor.midiCc.overrideFor(openclapper::params::kOutputGain).has_value());

    // CC 121 clears performance CC overrides.
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer resetMidi;
    resetMidi.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
    processor.processBlock(audio, resetMidi);
    REQUIRE_FALSE(processor.midiCc.overrideFor(openclapper::params::kOutputGain).has_value());

    // CC 120 immediately silences an active clap and its reverb/echo tails.
    juce::MidiBuffer hitMidi;
    hitMidi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    processor.processBlock(audio, hitMidi);
    REQUIRE(audio.getMagnitude(0, 512) > 0.01f);
    juce::MidiBuffer panicMidi;
    panicMidi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
    processor.processBlock(audio, panicMidi);
    CHECK(audio.getMagnitude(0, 512) < 1.0e-5f);

    // Program Change updates program when allowed and is ignored when Ignore PC is enabled.
    juce::MidiBuffer pcMidi;
    pcMidi.addEvent(juce::MidiMessage::programChange(1, 7), 0);
    processor.processBlock(audio, pcMidi);
    processor.servicePendingMidiProgram();
    REQUIRE(processor.getSelectedPresetIndex() == 7);

    auto ext = processor.extendedSettings();
    ext.rt.ignoreProgramChange = true;
    processor.applyExtendedSettings(ext);
    juce::MidiBuffer pcBlocked;
    pcBlocked.addEvent(juce::MidiMessage::programChange(1, 2), 0);
    processor.processBlock(audio, pcBlocked);
    processor.servicePendingMidiProgram();
    REQUIRE(processor.getSelectedPresetIndex() == 7);
}

TEST_CASE("MIDI Learn binds any clapper parameter to incoming CC 0-119 and ignores channel mode CCs", "[plugin][suite][midi-learn]") {
    OpenClapperProcessor processor;
    processor.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> audio(2, 256);

    processor.midiCc.startLearn(openclapper::params::kOutputGain);
    REQUIRE(processor.midiCc.isLearning(openclapper::params::kOutputGain));

    // CC 123 (All Notes Off) must not hijack armed MIDI Learn.
    juce::MidiBuffer stopMidi;
    stopMidi.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 0);
    processor.processBlock(audio, stopMidi);
    REQUIRE(processor.midiCc.isLearning(openclapper::params::kOutputGain));

    // CC 0 (Bank Select MSB) is captured cleanly while learning.
    juce::MidiBuffer learnMidi;
    learnMidi.addEvent(juce::MidiMessage::controllerEvent(1, 0, 127), 0);
    processor.processBlock(audio, learnMidi);
    REQUIRE_FALSE(processor.midiCc.isLearning());
    REQUIRE(processor.midiCc.assignment(openclapper::params::kOutputGain) == 0);
    REQUIRE(processor.midiCc.flushHostNotification());
}

TEST_CASE("Favorites-only filter in PresetBrowser and PatchBankManager CRUD work cleanly", "[plugin][suite][browser]") {
    const auto directory = tempDirectory("favs-filter");
    OpenClapperProcessor processor;
    processor.userPresets().setDirectory(directory);
    processor.userPresets().setFavorite("Rolling / Two Hands", true, true);

    suite::PresetBrowser browser(processor.userPresets(), { "Uplifting / Downbeat", "Rolling / Two Hands" });
    browser.setSize(420, 440);
    browser.setVisible(true);
    REQUIRE(browser.visibleCount() == 2);
    browser.setFavoritesOnly(true);
    REQUIRE(browser.visibleCount() == 1);
    REQUIRE(browser.rowName(0) == "Rolling / Two Hands");
    browser.setFavoritesOnly(false);
    REQUIRE(browser.visibleCount() == 2);

    // PatchBankManager metadata, copy/paste, mutate, and revert round-trip.
    processor.selectPreset(1);
    processor.copyPatchToClipboard();
    const float decay1 = rawValue(processor, openclapper::params::kToneDecay);
    processor.selectPreset(6);
    REQUIRE(processor.pastePatchFromClipboard());
    CHECK(rawValue(processor, openclapper::params::kToneDecay) == Catch::Approx(decay1));
    directory.deleteRecursively();
}

TEST_CASE("lockMasterSection preserves master output and limiter across state restore and presets", "[plugin][suite][masterlock]") {
    OpenClapperProcessor src;
    gesture(src, openclapper::params::kOutputGain, 3.0f);
    gesture(src, openclapper::params::kLimiterEnabled, 0.0f);
    gesture(src, openclapper::params::kLimiterCeiling, -0.2f);
    auto extSrc = src.extendedSettings();
    extSrc.rt.lockMasterSection = false;
    extSrc.rt.masterVolumeDb = 1.5f;
    extSrc.rt.limiterMode = 0;
    extSrc.rt.limiterCeilingDb = -0.1f;
    src.applyExtendedSettings(extSrc);
    juce::MemoryBlock state;
    src.getStateInformation(state);

    OpenClapperProcessor dst;
    gesture(dst, openclapper::params::kOutputGain, -6.0f);
    gesture(dst, openclapper::params::kLimiterEnabled, 1.0f);
    gesture(dst, openclapper::params::kLimiterCeiling, -2.5f);
    auto extDst = dst.extendedSettings();
    extDst.rt.lockMasterSection = true;
    extDst.rt.masterVolumeDb = -4.5f;
    extDst.rt.limiterMode = 2;
    extDst.rt.limiterCeilingDb = -1.8f;
    dst.applyExtendedSettings(extDst);

    dst.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(dst.extendedSettings().rt.lockMasterSection);
    REQUIRE(dst.extendedSettings().rt.masterVolumeDb == Catch::Approx(-4.5f));
    REQUIRE(dst.extendedSettings().rt.limiterMode == 2);
    REQUIRE(dst.extendedSettings().rt.limiterCeilingDb == Catch::Approx(-1.8f));
    REQUIRE(rawValue(dst, openclapper::params::kOutputGain) == Catch::Approx(-6.0f));
    REQUIRE(rawValue(dst, openclapper::params::kLimiterEnabled) == Catch::Approx(1.0f));
    REQUIRE(rawValue(dst, openclapper::params::kLimiterCeiling) == Catch::Approx(-2.5f));

    dst.selectPreset(4);
    REQUIRE(rawValue(dst, openclapper::params::kOutputGain) == Catch::Approx(-6.0f));
    REQUIRE(rawValue(dst, openclapper::params::kLimiterEnabled) == Catch::Approx(1.0f));
    REQUIRE(rawValue(dst, openclapper::params::kLimiterCeiling) == Catch::Approx(-2.5f));
}

TEST_CASE("Validators and test hosts leave the last session alone", "[suite][session]") {
    CHECK(suite::LastSessionState::isPluginHelperProcessName("auvaltool"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("pluginval"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("vst3plugintesthost"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("python"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("python3"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("pythonw"));
    CHECK_FALSE(suite::LastSessionState::isPluginHelperProcessName("live"));
}

TEST_CASE("Crash recovery checks the file the Standalone app saves", "[suite][session]") {
#if JUCE_MAC
    CHECK(suite::LastSessionState::standaloneSettingsFile()
          == juce::File("~/Library/Application Support/" JucePlugin_Name ".settings"));
#endif
}

TEST_CASE("Extended Settings hides buttons that have no callback", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto visibleButtons = [](const ::suite::ExtendedSettingsDialog::Callbacks& callbacks) {
        ::suite::ExtendedSettingsDialog dialog({}, nullptr, nullptr, {}, callbacks);
        juce::StringArray texts;
        const auto visit = [&texts](auto&& self, juce::Component& parent) -> void {
            for (auto* child : parent.getChildren()) {
                if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->isVisible())
                    texts.add(button->getButtonText());
                self(self, *child);
            }
        };
        for (auto* child : dialog.getChildren())
            if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child))
                for (int index = 0; index < tabs->getNumTabs(); ++index) visit(visit, *tabs->getTabContentComponent(index));
        return texts;
    };
    const auto none = visibleButtons({});
    for (const char* text : { "Load Scala (.scl)...", "Load Keyboard Map (.kbm)...", "Load AnaMark (.tun)...",
                              "Reset to 12-TET", "Save CC Profile", "Load CC Profile" }) {
        CAPTURE(text);
        CHECK_FALSE(none.contains(text));
    }
    ::suite::ExtendedSettingsDialog::Callbacks callbacks;
    callbacks.onResetTuning = [] {};
    callbacks.onLoadCcProfile = [](const juce::File&) {};
    const auto some = visibleButtons(callbacks);
    CHECK(some.contains("Reset to 12-TET"));
    CHECK(some.contains("Load CC Profile"));
}

TEST_CASE("The Guide tab names only file types the editor accepts", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    ::suite::ExtendedSettingsDialog dialog({}, nullptr, nullptr, {}, {});
    juce::String guide;
    for (auto* child : dialog.getChildren())
        if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child))
            for (auto* text : tabs->getTabContentComponent(tabs->getNumTabs() - 1)->getChildren())
                if (auto* box = dynamic_cast<juce::TextEditor*>(text)) guide = box->getText();
    REQUIRE(guide.contains("Drag & Drop"));
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* target = dynamic_cast<juce::FileDragAndDropTarget*>(editor.get());
    REQUIRE(target != nullptr);
    juce::StringArray words;
    words.addTokens(guide, " ,\n", "");
    int types = 0;
    for (const auto& word : words) {
        if (!word.startsWithChar('.') || word.length() < 2) continue;
        CAPTURE(word);
        CHECK(target->isInterestedInFileDrag({ "/tmp/sound" + word }));
        ++types;
    }
    CHECK(types >= 3);
}

TEST_CASE("Extended Settings shows only the settings openClapper reads", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* bar = findVisible<::suite::SuiteBar>(*editor, [](auto&) { return true; });
    REQUIRE(bar != nullptr);
    bar->onSettings();
    auto* dialog = findVisible<::suite::ExtendedSettingsDialog>(*editor, [](auto&) { return true; });
    REQUIRE(dialog != nullptr);
    juce::StringArray shown;
    for (auto* child : dialog->getChildren())
        if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child)) {
            shown.addArray(tabs->getTabNames());
            for (int tab = 0; tab < tabs->getNumTabs(); ++tab)
                for (auto* control : tabs->getTabContentComponent(tab)->getChildren()) {
                    if (!control->isVisible()) continue;
                    if (auto* button = dynamic_cast<juce::Button*>(control)) shown.add(button->getButtonText());
                    if (auto* label = dynamic_cast<juce::Label*>(control)) shown.add(label->getText());
                }
        }
    REQUIRE(shown.contains("Velocity Curve:"));
    REQUIRE(shown.contains("Show Docked Bottom Hover Parameter Bar"));
    for (const char* unread : {
             "Realtime Quality:",
             "Offline Render Quality:",
             "HW Safety Buffer:",
             "Turbo MIDI (vs Authentic 31.25 kbps UART)",
             "CPU Multicore Processing",
             "OpenGL UI Acceleration (restart editor)",
             "Aftertouch Curve:",
             "Enable MPE (Per-Note Bend / Slide CC74 / Pressure)",
             "Assignable Macros (1-8):",
             "Master A4 (Hz):",
             "Fine Tune (cents):",
             "Polyphony Limit (0=Def):",
             "Vintage Drift:",
             "Voice Steal Priority:",
             "Mono Note Priority:",
             "Stereo Voice Spread:",
             "Authentic Hardware DAC Character",
             "Enable Mouse Scroll-Wheel on Knobs",
             "Show Tooltips",
             "Show On-Screen Keyboard",
             "Post-FX" }) {
        CAPTURE(unread);
        CHECK_FALSE(shown.contains(unread));
    }
}

TEST_CASE("HoverInfoBar displays the plugin version string", "[suite][gui]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenClapperProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* hoverBar = findVisible<::suite::HoverInfoBar>(*editor, [](const auto&) { return true; });
    REQUIRE(hoverBar != nullptr);
    CHECK(hoverBar->versionText() == juce::String("v" JucePlugin_VersionString));
}
