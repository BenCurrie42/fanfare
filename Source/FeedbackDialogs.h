#pragma once

#include <JuceHeader.h>

#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "FeedbackClient.h"
#include "ThemeManager.h"

// Small send-once dialogs behind the two feedback surfaces:
//  - "Suggest a controller..." in the Controller Profile editor
//  - "Send a feature request..." on the About screen
// Both post through FeedbackClient; see docs/privacy.html for the data
// contract (type + user-typed text + app version + random GUID, nothing else).
namespace Fanfare {

class FeedbackSendDialog : public juce::Component {
public:
  std::function<void()> onClose;

  FeedbackSendDialog(const juce::String &type, const juce::String &title,
                     const juce::String &hint, bool showGearFields)
      : dialogType(type), title(title), gearFields(showGearFields) {
    hintLabel.setText(hint, juce::dontSendNotification);
    hintLabel.setColour(juce::Label::textColourId,
                        ThemeManager::get(Theme::Role::textDim));
    hintLabel.setFont(BoutiqueLookAndFeel::uiFont(12.5f));
    addAndMakeVisible(hintLabel);

    makerLabel.setText("Maker:", juce::dontSendNotification);
    modelLabel.setText("Model:", juce::dontSendNotification);
    makerEditor.setTextToShowWhenEmpty("e.g. Roland",
                                       ThemeManager::get(Theme::Role::textFaint));
    modelEditor.setTextToShowWhenEmpty("e.g. RD-88",
                                       ThemeManager::get(Theme::Role::textFaint));
    if (gearFields) {
      addAndMakeVisible(makerLabel);
      addAndMakeVisible(makerEditor);
      addAndMakeVisible(modelLabel);
      addAndMakeVisible(modelEditor);
    }

    noteLabel.setText(gearFields ? "Note (optional):" : "Your request:",
                      juce::dontSendNotification);
    addAndMakeVisible(noteLabel);
    noteEditor.setMultiLine(true, true);
    noteEditor.setReturnKeyStartsNewLine(true);
    noteEditor.setTextToShowWhenEmpty(
        gearFields ? "Anything unusual about the layout (optional)"
                   : "Tell me what it should do",
        ThemeManager::get(Theme::Role::textFaint));
    addAndMakeVisible(noteEditor);

    statusLabel.setColour(juce::Label::textColourId,
                          ThemeManager::get(Theme::Role::textDim));
    statusLabel.setFont(BoutiqueLookAndFeel::uiFont(12.0f));
    addAndMakeVisible(statusLabel);

    privacyLabel.setText("Sends your text, the app version, and a random ID. "
                         "See the privacy policy.",
                         juce::dontSendNotification);
    privacyLabel.setFont(BoutiqueLookAndFeel::uiFont(11.0f));
    privacyLabel.setColour(juce::Label::textColourId,
                           ThemeManager::get(Theme::Role::textFaint));
    addAndMakeVisible(privacyLabel);

    sendBtn.setButtonText("Send");
    Fanfare::setButtonRole(sendBtn, Fanfare::ButtonRole::Primary);
    sendBtn.onClick = [this] { send(); };
    addAndMakeVisible(sendBtn);

    cancelBtn.setButtonText("Cancel");
    Fanfare::setButtonRole(cancelBtn, Fanfare::ButtonRole::Subtle);
    cancelBtn.onClick = [this] { close(); };
    addAndMakeVisible(cancelBtn);
  }

  ~FeedbackSendDialog() override = default;

  void paint(juce::Graphics &g) override {
    ModalFrame::paintOverlayScrimAndPanel(g, getLocalBounds(), panelBounds(),
                                          title, 44);
  }

  void resized() override {
    auto b = panelBounds().reduced(16);
    b.removeFromTop(40);
    hintLabel.setBounds(b.removeFromTop(gearFields ? 60 : 34));
    b.removeFromTop(8);
    if (gearFields) {
      auto gearRow = b.removeFromTop(26);
      makerLabel.setBounds(gearRow.removeFromLeft(52));
      makerEditor.setBounds(gearRow.removeFromLeft(gearRow.getWidth() / 2 - 8));
      gearRow.removeFromLeft(12);
      modelLabel.setBounds(gearRow.removeFromLeft(52));
      modelEditor.setBounds(gearRow);
      b.removeFromTop(8);
    }
    noteLabel.setBounds(b.removeFromTop(20));
    b.removeFromTop(4);
    noteEditor.setBounds(b.removeFromTop(gearFields ? 88 : 150));
    b.removeFromTop(8);
    statusLabel.setBounds(b.removeFromTop(20));
    privacyLabel.setBounds(b.removeFromTop(18));
    auto bottom = b.removeFromBottom(30);
    cancelBtn.setBounds(bottom.removeFromRight(90));
    bottom.removeFromRight(8);
    sendBtn.setBounds(bottom.removeFromRight(90));
  }

  void mouseDown(const juce::MouseEvent &e) override {
    if (!panelBounds().contains(e.getPosition()))
      close();
  }

private:
  juce::Rectangle<int> panelBounds() const {
    if (findParentComponentOfClass<juce::DialogWindow>() != nullptr)
      return getLocalBounds();
    return getLocalBounds().withSizeKeepingCentre(
        juce::jmin(520, getWidth() - 40),
        juce::jmin(gearFields ? 490 : 420, getHeight() - 40));
  }

  void send() {
    if (sending)
      return;
    const juce::String maker = makerEditor.getText().trim();
    const juce::String model = modelEditor.getText().trim();
    const juce::String note = noteEditor.getText().trim();
    if (gearFields && maker.isEmpty() && model.isEmpty()) {
      statusLabel.setText("Add at least a maker or a model.",
                          juce::dontSendNotification);
      return;
    }
    if (!gearFields && note.isEmpty()) {
      statusLabel.setText("Tell us what you'd like to see.",
                          juce::dontSendNotification);
      return;
    }
    sending = true;
    sendBtn.setEnabled(false);
    sendBtn.setButtonText("Sending...");
    statusLabel.setText("", juce::dontSendNotification);
    juce::Component::SafePointer<FeedbackSendDialog> safeThis(this);
    FeedbackClient::submit(
        dialogType, maker, model, note,
        [safeThis](bool sent, juce::String msg) {
          if (safeThis == nullptr)
            return;
          safeThis->statusLabel.setText(msg, juce::dontSendNotification);
          if (sent) {
            safeThis->sendBtn.setButtonText("Sent");
            juce::Timer::callAfterDelay(900, [safeThis] {
              if (safeThis != nullptr)
                safeThis->close();
            });
          } else {
            // Submission is already spooled locally; keep Send disabled so
            // clicking again doesn't queue duplicate entries.
            safeThis->sendBtn.setButtonText("Saved");
            safeThis->cancelBtn.setButtonText("Close");
          }
        });
  }

  void close() {
    if (onClose)
      onClose();
    else if (auto *dw = findParentComponentOfClass<juce::DialogWindow>())
      dw->exitModalState(0);
  }

  juce::String dialogType;
  juce::String title;
  bool gearFields = true;
  bool sending = false;
  juce::Label hintLabel, makerLabel, modelLabel, noteLabel, statusLabel,
      privacyLabel;
  juce::TextEditor makerEditor, modelEditor, noteEditor;
  juce::TextButton sendBtn, cancelBtn;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FeedbackSendDialog)
};

inline void showFeedbackDialog(const juce::String &type,
                               const juce::String &title,
                               const juce::String &hint, bool showGearFields,
                               std::function<void()> onClose = nullptr) {
  juce::DialogWindow::LaunchOptions o;
  auto *dlg = new FeedbackSendDialog(type, title, hint, showGearFields);
  dlg->onClose = std::move(onClose);
  dlg->setSize(520, showGearFields ? 490 : 420);
  o.content.setOwned(dlg);
  o.dialogTitle = title;
  o.dialogBackgroundColour = ThemeManager::get(Theme::Role::panel);
  o.escapeKeyTriggersCloseButton = true;
  o.useNativeTitleBar = true;
  o.resizable = false;
  o.launchAsync();
}

inline void showControllerSuggestDialog(std::function<void()> onClose = nullptr) {
  showFeedbackDialog(
      "template_request", "Suggest a controller",
      "Which keyboard should Fanfare know about? (Boards like RD-88, "
      "Fantom-0, CP88/CP73, SV-2, Krome, Kross, Keystage, PC4, SP6, SL88, "
      "and Oxygen Pro don't list factory knob/slider CCs in their manuals - "
      "if you have one, feel free to include the CCs it sends below!)",
      true, std::move(onClose));
}

inline void showFeatureRequestDialog(std::function<void()> onClose = nullptr) {
  showFeedbackDialog("feature_request", "Request a feature",
                     "What should Fanfare do for you on stage?", false,
                     std::move(onClose));
}

} // namespace Fanfare
