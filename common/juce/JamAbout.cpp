#include "JamAbout.h"

#include "JamFeatureTap.h"

namespace wormhole::jam {

using namespace colours;

namespace {

class AboutBox : public juce::Component {
 public:
  explicit AboutBox(const AboutText& t) {
    title_.setText(juce::String::fromUTF8(t.product.c_str()) + "  " + juce::String::fromUTF8(t.version.c_str()),
                   juce::dontSendNotification);
    title_.setFont(juce::FontOptions(17.0f, juce::Font::bold));
    title_.setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(title_);

    body_.setMultiLine(true);
    body_.setReadOnly(true);
    body_.setCaretVisible(false);
    body_.setScrollbarsShown(false);
    body_.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    body_.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    body_.setColour(juce::TextEditor::textColourId, kDim);
    body_.setFont(juce::FontOptions(13.0f));
    body_.setText(juce::String::fromUTF8((std::string(kMakerFull) + "\n" + kCopyright + "\n\n" + t.licence).c_str()));
    addAndMakeVisible(body_);

    if (!t.source.empty()) {
      const juce::String url = juce::String::fromUTF8(t.source.c_str());
      source_.setButtonText("Source: " + url);
      source_.setURL(juce::URL(url));
      source_.setFont(juce::FontOptions(13.0f), false, juce::Justification::centredLeft);
      addAndMakeVisible(source_);
    }
    setSize(380, 230);
  }

  void paint(juce::Graphics& g) override { g.fillAll(kBack); }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    title_.setBounds(r.removeFromTop(26));
    source_.setBounds(r.removeFromBottom(source_.isVisible() ? 22 : 0));
    body_.setBounds(r);
  }

 private:
  juce::Label title_;
  juce::TextEditor body_;
  juce::HyperlinkButton source_;
};

}  // namespace

AboutButton::AboutButton(AboutText about) : juce::TextButton("About"), text_(std::move(about)) {
  setTooltip("Who made this plugin, its licence and its source");
  onClick = [this] {
    // Shown inside the plugin's window (a DAW's own window holds it), owned by the call-out, gone when it closes.
    auto* window = getTopLevelComponent();
    juce::CallOutBox::launchAsynchronously(std::make_unique<AboutBox>(text_), window->getLocalArea(this, getLocalBounds()),
                                           window);
  };
}

}  // namespace wormhole::jam
