#pragma once

#include <JuceHeader.h>
#include "ButtonRoles.h"
#include "FanfareEngine.h"
#include "HelpLauncher.h"
#include "ThemeManager.h"
#include "MidiLearnBus.h"
#include "SetupMidiTriggers.h"
#include "FanfareConstants.h"
#include <thread>

class PdfChartViewer : public juce::Component {
public:
    PdfChartViewer() { setOpaque(true); setWantsKeyboardFocus(true); }

    std::function<void(int, int)> onPageChanged;

    void loadPdf(const juce::File& file, int initialPage = 0) {
        currentPage = juce::jmax(0, initialPage);
        pages.clear();
        if (!file.existsAsFile()) {
            statusText = "PDF file not found: " + file.getFullPathName();
            loadedPath.clear();
            repaint();
            return;
        }
        if (loadedPath == file.getFullPathName() && !pages.empty()) {
            setPage(currentPage);
            return;
        }
        loadedPath = file.getFullPathName();
        statusText = "Rendering PDF chart...";
        repaint();

        auto cacheDir = FanfareConstants::getAppDirectory()
            .getChildFile("pdf_cache")
            .getChildFile(juce::String::toHexString(loadedPath.hashCode64()) + "_" +
                          juce::String(file.getLastModificationTime().toMilliseconds()));
        if (cacheDir.getChildFile("page_0.png").existsAsFile()) {
            loadCachedPages(cacheDir);
            return;
        }

        cacheDir.createDirectory();
        juce::Component::SafePointer<PdfChartViewer> safeThis(this);
        juce::String pdfPathCopy = loadedPath;
        std::thread([safeThis, pdfPathCopy, cacheDir]() {
            renderPdfToCache(juce::File(pdfPathCopy), cacheDir);
            juce::MessageManager::callAsync([safeThis, pdfPathCopy, cacheDir]() {
                if (safeThis == nullptr || safeThis->loadedPath != pdfPathCopy)
                    return;
                safeThis->loadCachedPages(cacheDir);
            });
        }).detach();
    }

    void clear() {
        loadedPath.clear();
        pages.clear();
        currentPage = 0;
        statusText.clear();
        repaint();
    }

    void setPage(int p) {
        if (pages.empty()) { currentPage = 0; repaint(); return; }
        currentPage = juce::jlimit(0, (int)pages.size() - 1, p);
        if (onPageChanged) onPageChanged(currentPage, (int)pages.size());
        repaint();
    }

    void nextPage() { setPage(currentPage + 1); }
    void prevPage() { setPage(currentPage - 1); }
    int getCurrentPage() const { return currentPage; }
    int getPageCount() const { return (int)pages.size(); }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xff121216));
        if (pages.empty()) {
            g.setColour(ThemeManager::get(Theme::Role::textDim));
            g.setFont(15.0f);
            g.drawText(statusText.isEmpty() ? "No PDF loaded" : statusText,
                       getLocalBounds().reduced(20), juce::Justification::centred, true);
            return;
        }
        const auto& img = pages[(size_t)juce::jlimit(0, (int)pages.size() - 1, currentPage)];
        if (img.isValid()) {
            auto area = getLocalBounds().reduced(10).toFloat();
            g.drawImage(img, area, juce::RectanglePlacement::centred);
        }
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (pages.size() <= 1) return;
        if (e.x < getWidth() / 3) prevPage();
        else if (e.x > (getWidth() * 2) / 3) nextPage();
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (key == juce::KeyPress::rightKey || key == juce::KeyPress::pageDownKey || key == juce::KeyPress::spaceKey) {
            nextPage(); return true;
        }
        if (key == juce::KeyPress::leftKey || key == juce::KeyPress::pageUpKey) {
            prevPage(); return true;
        }
        return false;
    }

private:
    void loadCachedPages(const juce::File& cacheDir) {
        pages.clear();
        for (int i = 0; i < 200; ++i) {
            auto f = cacheDir.getChildFile("page_" + juce::String(i) + ".png");
            if (!f.existsAsFile()) break;
            auto img = juce::ImageFileFormat::loadFrom(f);
            if (img.isValid()) pages.push_back(img);
        }
        if (pages.empty())
            statusText = "Could not render PDF pages.";
        setPage(currentPage);
    }

    static void renderPdfToCache(const juce::File& pdfFile, const juce::File& cacheDir) {
        juce::String safePdf = pdfFile.getFullPathName().replace("'", "''");
        juce::String safeOut = cacheDir.getFullPathName().replace("'", "''");
#if JUCE_WINDOWS
        juce::String ps =
            "Add-Type -AssemblyName System.Runtime.WindowsRuntime; "
            "$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { "
            "$_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and "
            "$_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]; "
            "function Await($op, $t) { $asTask.MakeGenericMethod($t).Invoke($null, @($op)).GetAwaiter().GetResult() }; "
            "[Windows.Storage.StorageFile, Windows.Storage, ContentType=WindowsRuntime] | Out-Null; "
            "[Windows.Data.Pdf.PdfDocument, Windows.Data.Pdf, ContentType=WindowsRuntime] | Out-Null; "
            "[Windows.Storage.Streams.InMemoryRandomAccessStream, Windows.Storage.Streams, ContentType=WindowsRuntime] | Out-Null; "
            "$sf = Await ([Windows.Storage.StorageFile]::GetFileFromPathAsync('" + safePdf + "')) ([Windows.Storage.StorageFile]); "
            "$doc = Await ([Windows.Data.Pdf.PdfDocument]::LoadFromFileAsync($sf)) ([Windows.Data.Pdf.PdfDocument]); "
            "$opts = New-Object Windows.Data.Pdf.PdfPageRenderOptions; $opts.DestinationWidth = 1400; "
            "for ($i = 0; $i -lt $doc.PageCount; $i++) { "
            "$p = $doc.GetPage($i); "
            "$ms = New-Object Windows.Storage.Streams.InMemoryRandomAccessStream; "
            "$null = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction' })[0].Invoke($null, @($p.RenderToStreamAsync($ms, $opts))).GetAwaiter().GetResult(); "
            "$ms.Seek(0); $net = [System.IO.WindowsRuntimeStreamExtensions]::AsStreamForRead($ms); "
            "$fs = [System.IO.File]::Create('" + safeOut + "\\page_' + $i + '.png'); "
            "$net.CopyTo($fs); $fs.Close(); $ms.Dispose(); $p.Dispose(); }";
        juce::ChildProcess cp;
        if (cp.start(juce::StringArray{ "powershell.exe", "-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-Command", ps }))
            cp.waitForProcessToFinish(30000);
#elif JUCE_MAC
        juce::String swift =
            "import PDFKit; import AppKit; "
            "let url = URL(fileURLWithPath: \"" + pdfFile.getFullPathName().replace("\"", "\\\"") + "\"); "
            "if let doc = PDFDocument(url: url) { "
            "for i in 0..<doc.pageCount { if let p = doc.page(at: i) { "
            "let r = p.bounds(for: .mediaBox); let scale: CGFloat = 1400.0 / max(1.0, r.width); "
            "let sz = NSSize(width: r.width * scale, height: r.height * scale); "
            "let img = p.thumbnail(of: sz, for: .mediaBox); "
            "if let tiff = img.tiffRepresentation, let rep = NSBitmapImageRep(data: tiff), let png = rep.representation(using: .png, properties: [:]) { "
            "try? png.write(to: URL(fileURLWithPath: \"" + cacheDir.getFullPathName().replace("\"", "\\\"") + "/page_\\(i).png\")); "
            "} } } }";
        juce::ChildProcess cp;
        if (cp.start(juce::StringArray{ "/usr/bin/swift", "-e", swift }))
            cp.waitForProcessToFinish(30000);
#endif
    }

    juce::String loadedPath;
    juce::String statusText;
    std::vector<juce::Image> pages;
    int currentPage = 0;
};

class StageLiveNotesViewer : public juce::Component {
public:
    StageLiveNotesViewer(FanfareEngine& eng) : engine(eng) {
        setOpaque(true);
    }

    void setContent(const juce::String& text) {
        rawText = text;
        updateContentHeight();
        repaint();
    }

    void setMonospace(bool mono) {
        isMonospace = mono;
        updateContentHeight();
        repaint();
    }

    void setFontSize(float sz) {
        fontSize = sz;
        updateContentHeight();
        repaint();
    }

    struct Token {
        enum Type { NormalText, ColoredText, ChordBadge };
        Type type = NormalText;
        juce::String text;
        juce::Colour colour;
        bool isBold = false;
    };

    struct ParsedLine {
        std::vector<Token> tokens;
        bool isHeading = false;
        int headingLevel = 0;
        juce::String headingText;
    };

    std::vector<ParsedLine> parseLines() const {
        std::vector<ParsedLine> result;
        auto lines = juce::StringArray::fromLines(rawText);

        const auto textCol    = ThemeManager::get(Theme::Role::text);
        const auto brightCol  = ThemeManager::get(Theme::Role::text);
        const auto accentCol  = ThemeManager::get(Theme::Role::accent);
        const auto okCol      = ThemeManager::get(Theme::Role::ok);
        const auto fohCol     = ThemeManager::get(Theme::Role::foh);
        const auto dangerCol  = ThemeManager::get(Theme::Role::danger);
        const auto synthCol   = ThemeManager::get(Theme::Role::catKeyboard);

        for (auto line : lines) {
            ParsedLine pl;
            auto trimmed = line.trim();

            if (trimmed.startsWith("### ")) {
                pl.isHeading = true;
                pl.headingLevel = 3;
                pl.headingText = trimmed.substring(4);
                result.push_back(pl);
                continue;
            } else if (trimmed.startsWith("## ")) {
                pl.isHeading = true;
                pl.headingLevel = 2;
                pl.headingText = trimmed.substring(3);
                result.push_back(pl);
                continue;
            } else if (trimmed.startsWith("# ")) {
                pl.isHeading = true;
                pl.headingLevel = 1;
                pl.headingText = trimmed.substring(2);
                result.push_back(pl);
                continue;
            }

            int idx = 0;
            int len = line.length();
            juce::String curPlain;

            auto flushPlain = [&]() {
                if (curPlain.isNotEmpty()) {
                    Token t;
                    t.type = Token::NormalText;
                    t.text = curPlain;
                    t.colour = textCol;
                    pl.tokens.push_back(t);
                    curPlain.clear();
                }
            };

            while (idx < len) {
                if (idx + 1 < len && line[idx] == '*' && line[idx + 1] == '*') {
                    int endBold = line.indexOf(idx + 2, "**");
                    if (endBold > idx + 1) {
                        flushPlain();
                        Token t;
                        t.type = Token::ColoredText;
                        t.text = line.substring(idx + 2, endBold);
                        t.colour = brightCol;
                        t.isBold = true;
                        pl.tokens.push_back(t);
                        idx = endBold + 2;
                        continue;
                    }
                }

                if (line[idx] == '[') {
                    int closeBracket = line.indexOf(idx, "]");
                    if (closeBracket > idx) {
                        juce::String tagContent = line.substring(idx + 1, closeBracket).trim();
                        juce::String tagLower = tagContent.toLowerCase();

                        juce::Colour tagCol = juce::Colours::transparentBlack;
                        if (tagLower == "blue" || tagLower == "cyan") tagCol = accentCol;
                        else if (tagLower == "green") tagCol = okCol;
                        else if (tagLower == "yellow" || tagLower == "amber") tagCol = fohCol;
                        else if (tagLower == "white") tagCol = brightCol;
                        else if (tagLower == "red") tagCol = dangerCol;
                        else if (tagLower == "purple" || tagLower == "magenta") tagCol = synthCol;

                        if (!tagCol.isTransparent()) {
                            juce::String closeTagStr = "[/" + tagLower + "]";
                            int endTag = line.indexOfIgnoreCase(closeBracket + 1, closeTagStr);
                            if (endTag > closeBracket) {
                                flushPlain();
                                Token t;
                                t.type = Token::ColoredText;
                                t.text = line.substring(closeBracket + 1, endTag);
                                t.colour = tagCol;
                                t.isBold = true;
                                pl.tokens.push_back(t);
                                idx = endTag + closeTagStr.length();
                                continue;
                            }
                        }

                        if (tagLower == "chord") {
                            int endTag = line.indexOfIgnoreCase(closeBracket + 1, "[/chord]");
                            if (endTag > closeBracket) {
                                flushPlain();
                                Token t;
                                t.type = Token::ChordBadge;
                                t.text = line.substring(closeBracket + 1, endTag);
                                t.colour = accentCol;
                                pl.tokens.push_back(t);
                                idx = endTag + 8;
                                continue;
                            }
                        } else if (isLikelyChord(tagContent)) {
                            flushPlain();
                            Token t;
                            t.type = Token::ChordBadge;
                            t.text = tagContent;
                            t.colour = accentCol;
                            pl.tokens.push_back(t);
                            idx = closeBracket + 1;
                            continue;
                        }
                    }
                }

                curPlain += juce::String::charToString(line[idx]);
                idx++;
            }
            flushPlain();
            result.push_back(pl);
        }
        return result;
    }

    static bool isLikelyChord(const juce::String& s) {
        if (s.isEmpty() || s.length() > 14) return false;
        juce::juce_wchar root = s[0];
        if (root < 'A' || root > 'G') return false;
        return true;
    }

    void updateContentHeight() {
        const float endY = layoutOrPaint(nullptr);
        int parentH = getParentComponent() ? getParentComponent()->getHeight() : 400;
        setSize(juce::jmax(200, getWidth()), juce::jmax(parentH, (int)std::ceil(endY) + 40));
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(ThemeManager::get(Theme::Role::sunken));

        if (rawText.trim().isEmpty()) {
            g.setColour(ThemeManager::get(Theme::Role::textDim));
            g.setFont(juce::FontOptions(fontSize > 0 ? fontSize : 20.0f));
            g.drawText("No notes or chord charts for this song. Switch to EDIT MODE to type or import notes.",
                       getLocalBounds().reduced(20), juce::Justification::centredTop, true);
            return;
        }

        layoutOrPaint(&g);
    }

    float layoutOrPaint(juce::Graphics* g) {
        const float sz = fontSize > 0 ? fontSize : 22.0f;
        const float lineH = sz * 1.45f;
        const float leftMargin = 20.0f;
        const float maxRight = (float)juce::jmax(140, getWidth() - 20);
        float curY = 16.0f;

        juce::Font baseFont = isMonospace
            ? juce::Font(juce::FontOptions().withName(juce::Font::getDefaultMonospacedFontName()).withHeight(sz))
            : juce::Font(juce::FontOptions(sz));

        const auto accentCol = ThemeManager::get(Theme::Role::accent);
        const auto fohCol    = ThemeManager::get(Theme::Role::foh);
        const auto okCol     = ThemeManager::get(Theme::Role::ok);

        auto parsed = parseLines();

        for (const auto& pl : parsed) {
            if (pl.isHeading) {
                float hSize = pl.headingLevel == 1 ? sz * 1.35f : (pl.headingLevel == 2 ? sz * 1.2f : sz * 1.1f);
                juce::Colour hCol = pl.headingLevel == 1 ? accentCol : (pl.headingLevel == 2 ? fohCol : okCol);

                if (g != nullptr) {
                    juce::Font hFont = baseFont.withHeight(hSize).boldened();
                    g->setFont(hFont);
                    g->setColour(hCol);
                    g->drawText(pl.headingText, 20, (int)curY, getWidth() - 40, (int)(hSize * 1.2f), juce::Justification::left);

                    if (pl.headingLevel == 1) {
                        g->setColour(hCol.withAlpha(0.35f));
                        g->drawLine(20.0f, curY + hSize * 1.2f + 2.0f, (float)getWidth() - 20.0f, curY + hSize * 1.2f + 2.0f, 1.0f);
                    }
                }

                curY += lineH * 1.5f;
                continue;
            }

            if (pl.tokens.empty()) {
                curY += lineH;
                continue;
            }

            float curX = leftMargin;
            for (const auto& tok : pl.tokens) {
                if (tok.type == Token::ChordBadge) {
                    juce::Font cFont = baseFont.withHeight(sz).boldened();
                    float strW = (float)cFont.getStringWidth(tok.text);
                    float badgeW = strW + 12.0f;
                    float badgeH = sz * 1.2f;

                    if (curX > leftMargin && curX + badgeW > maxRight) {
                        curX = leftMargin;
                        curY += lineH;
                    }

                    if (g != nullptr) {
                        g->setFont(cFont);
                        juce::Rectangle<float> badgeRect(curX, curY + (lineH - badgeH) * 0.5f, badgeW, badgeH);
                        g->setColour(accentCol.withAlpha(0.16f));
                        g->fillRoundedRectangle(badgeRect, 3.0f);
                        g->setColour(accentCol.withAlpha(0.60f));
                        g->drawRoundedRectangle(badgeRect, 3.0f, 1.0f);

                        g->setColour(accentCol);
                        g->drawText(tok.text, badgeRect, juce::Justification::centred, false);
                    }
                    curX += badgeW + 4.0f;
                } else {
                    juce::Font tFont = tok.isBold ? baseFont.boldened() : baseFont;
                    if (g != nullptr) {
                        g->setFont(tFont);
                        g->setColour(tok.colour);
                    }

                    // Word-wrap text tokens so long lines wrap cleanly in View Mode
                    int pos = 0;
                    const int len = tok.text.length();
                    while (pos < len) {
                        int next = pos;
                        while (next < len && tok.text[next] != ' ' && tok.text[next] != '\t')
                            ++next;
                        while (next < len && (tok.text[next] == ' ' || tok.text[next] == '\t'))
                            ++next;

                        const juce::String chunk = tok.text.substring(pos, next);
                        const juce::String trimmed = chunk.trimEnd();
                        const float trimmedW = (float)tFont.getStringWidth(trimmed);
                        const float chunkW = (float)tFont.getStringWidth(chunk);

                        if (curX > leftMargin && curX + trimmedW > maxRight) {
                            curX = leftMargin;
                            curY += lineH;
                            const juce::String leadTrimmed = chunk.trimStart();
                            if (leadTrimmed.isNotEmpty()) {
                                const float lw = (float)tFont.getStringWidth(leadTrimmed);
                                if (g != nullptr)
                                    g->drawText(leadTrimmed, (int)curX, (int)curY, (int)lw + 4, (int)lineH, juce::Justification::left, false);
                                curX += lw;
                            }
                        } else {
                            if (g != nullptr)
                                g->drawText(chunk, (int)curX, (int)curY, (int)chunkW + 4, (int)lineH, juce::Justification::left, false);
                            curX += chunkW;
                        }
                        pos = next;
                    }
                }
            }
            curY += lineH;
        }
        return curY;
    }

private:
    FanfareEngine& engine;
    juce::String rawText;
    bool isMonospace = true;
    float fontSize = 22.0f;
};

class GigNotepadComponent : public juce::Component,
                            public juce::TextEditor::Listener {
public:
    GigNotepadComponent(FanfareEngine& eng) : engine(eng) {
        setOpaque(true);

        songTitleLabel.setFont(juce::FontOptions("Barlow Condensed", 15.0f, juce::Font::bold));
        songTitleLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::engrave));
        songTitleLabel.setText("GIG NOTEPAD", juce::dontSendNotification);
        addAndMakeVisible(songTitleLabel);

        // Live Mode Lock Toggle
        liveModeBtn.setButtonText("LIVE LOCKED");
        liveModeBtn.setClickingTogglesState(true);
        liveModeBtn.setToggleState(true, juce::dontSendNotification);
        Fanfare::setButtonRole(liveModeBtn, Fanfare::ButtonRole::Primary);
        liveModeBtn.onClick = [this] {
            updateLiveEditModeState();
        };
        addAndMakeVisible(liveModeBtn);
        Fanfare::styleHelpButton(helpBtn, "#gig-notepad", "Open the Gig Notepad & Chord Charts section of the User's Manual");
        addAndMakeVisible(helpBtn);

        zoomOutBtn.setButtonText("A-");
        Fanfare::setButtonRole(zoomOutBtn, Fanfare::ButtonRole::Standard);
        zoomOutBtn.onClick = [this] { changeFontSize(-2.0f); };
        addAndMakeVisible(zoomOutBtn);

        zoomInBtn.setButtonText("A+");
        Fanfare::setButtonRole(zoomInBtn, Fanfare::ButtonRole::Standard);
        zoomInBtn.onClick = [this] { changeFontSize(2.0f); };
        addAndMakeVisible(zoomInBtn);

        fontSizeLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::bold));
        fontSizeLabel.setJustificationType(juce::Justification::centred);
        fontSizeLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
        addAndMakeVisible(fontSizeLabel);

        fontTypeBtn.setButtonText("MONO");
        Fanfare::setButtonRole(fontTypeBtn, Fanfare::ButtonRole::Standard);
        fontTypeBtn.onClick = [this] {
            bool isMono = !engine.getNoteIsMonospace();
            engine.setNoteIsMonospace(isMono);
            fontTypeBtn.setButtonText(isMono ? "MONO" : "SANS");
            applyEditorFont();
        };
        addAndMakeVisible(fontTypeBtn);

        // Format Toolbar Buttons
        auto styleFmtBtn = [this](juce::TextButton& b, const juce::String& label, const juce::String& tag) {
            b.setButtonText(label);
            Fanfare::setButtonRole(b, Fanfare::ButtonRole::Standard);
            b.onClick = [this, tag] { insertFormatTag(tag); };
            addAndMakeVisible(b);
        };
        styleFmtBtn(btnBold,   "B",       "bold");
        styleFmtBtn(btnBlue,   "BLUE",    "blue");
        styleFmtBtn(btnGreen,  "GREEN",   "green");
        styleFmtBtn(btnYellow, "AMBER",   "yellow");
        styleFmtBtn(btnWhite,  "HI-TEXT", "white");
        styleFmtBtn(btnRed,    "RED",     "red");
        styleFmtBtn(btnChord,  "[CHORD]", "chord");
        Fanfare::setButtonRole(btnChord, Fanfare::ButtonRole::Primary);

        importBtn.setButtonText("IMPORT");
        Fanfare::setButtonRole(importBtn, Fanfare::ButtonRole::Standard);
        importBtn.onClick = [this] { importFilePrompt(); };
        addAndMakeVisible(importBtn);

        attachPdfBtn.setButtonText("+ PDF");
        attachPdfBtn.setTooltip("Attach a PDF chart / lead sheet to this tab (per-song)");
        Fanfare::setButtonRole(attachPdfBtn, Fanfare::ButtonRole::Standard);
        attachPdfBtn.onClick = [this] { attachPdfPrompt(); };
        addAndMakeVisible(attachPdfBtn);

        pdfViewer.onPageChanged = [this](int cur, int total) {
            if (activeTab >= 0 && activeTab < (int)tabs.size()) {
                tabs[activeTab].pdfPage = cur;
                engine.setNotes(tabs);
            }
            pdfPageLabel.setText("Pg " + juce::String(cur + 1) + "/" + juce::String(total), juce::dontSendNotification);
        };
        addChildComponent(pdfViewer);

        pdfPrevBtn.setButtonText("<");
        pdfPrevBtn.onClick = [this] { prevPdfPage(); };
        addChildComponent(pdfPrevBtn);

        pdfPageLabel.setText("Pg 1/1", juce::dontSendNotification);
        pdfPageLabel.setJustificationType(juce::Justification::centred);
        pdfPageLabel.setFont(BoutiqueLookAndFeel::monoFont(11.5f));
        addChildComponent(pdfPageLabel);

        pdfNextBtn.setButtonText(">");
        pdfNextBtn.onClick = [this] { nextPdfPage(); };
        addChildComponent(pdfNextBtn);

        pdfMidiPrevBtn.setButtonText("MIDI <");
        pdfMidiPrevBtn.setTooltip("Learn MIDI CC/PC for Previous PDF Page");
        pdfMidiPrevBtn.onClick = [this] { armPdfMidiLearn(false); };
        addChildComponent(pdfMidiPrevBtn);

        pdfMidiNextBtn.setButtonText("MIDI >");
        pdfMidiNextBtn.setTooltip("Learn MIDI CC/PC for Next PDF Page");
        pdfMidiNextBtn.onClick = [this] { armPdfMidiLearn(true); };
        addChildComponent(pdfMidiNextBtn);

        pdfDetachBtn.setButtonText("TEXT");
        pdfDetachBtn.setTooltip("Detach PDF and return to text notes for this tab");
        pdfDetachBtn.onClick = [this] {
            if (activeTab >= 0 && activeTab < (int)tabs.size()) {
                tabs[activeTab].pdfPath.clear();
                tabs[activeTab].pdfPage = 0;
                engine.setNotes(tabs);
                loadActiveTabContent();
            }
        };
        addChildComponent(pdfDetachBtn);

        addTabBtn.setButtonText("+ TAB");
        Fanfare::setButtonRole(addTabBtn, Fanfare::ButtonRole::Standard);
        addTabBtn.onClick = [this] { addNewTabPrompt(); };
        addAndMakeVisible(addTabBtn);

        manageTabsBtn.setButtonText("TABS...");
        Fanfare::setButtonRole(manageTabsBtn, Fanfare::ButtonRole::Standard);
        manageTabsBtn.onClick = [this] { showTabManagementMenu(); };
        addAndMakeVisible(manageTabsBtn);

        // Configure Live Stage Viewer
        liveViewer = std::make_unique<StageLiveNotesViewer>(engine);
        liveViewport.setViewedComponent(liveViewer.get(), false);
        liveViewport.setScrollBarsShown(true, false);
        addAndMakeVisible(liveViewport);

        // Configure Main Text Editor
        textEditor.setMultiLine(true);
        textEditor.setReturnKeyStartsNewLine(true);
        textEditor.setTabKeyUsedAsCharacter(true);
        textEditor.setScrollbarsShown(true);
        textEditor.addListener(this);
        textEditor.setColour(juce::TextEditor::backgroundColourId, ThemeManager::get(Theme::Role::sunken));
        textEditor.setColour(juce::TextEditor::textColourId, ThemeManager::get(Theme::Role::text));
        textEditor.setColour(juce::TextEditor::outlineColourId, ThemeManager::get(Theme::Role::border));
        textEditor.setColour(juce::TextEditor::focusedOutlineColourId, ThemeManager::get(Theme::Role::accent));
        textEditor.setColour(juce::TextEditor::highlightColourId, ThemeManager::get(Theme::Role::accent).withAlpha(0.30f));
        addChildComponent(textEditor);

        loadFromEngine();
        updateLiveEditModeState();

        juce::Component::SafePointer<GigNotepadComponent> safeInit(this);
        engine.addNotesListener(this, [safeInit] {
            if (safeInit != nullptr)
                safeInit->loadFromEngine();
        });
        lookAndFeelChanged();
    }

    void lookAndFeelChanged() override {
        const auto& t = ThemeManager::getInstance().active();
        songTitleLabel.setColour(juce::Label::textColourId, t.engrave);
        fontSizeLabel.setColour(juce::Label::textColourId, t.textDim);
        textEditor.setColour(juce::TextEditor::backgroundColourId, t.dark ? t.sunken : t.raised);
        textEditor.setColour(juce::TextEditor::textColourId, t.text);
        textEditor.setColour(juce::TextEditor::outlineColourId, t.dark ? t.border : t.borderStrong);
        textEditor.setColour(juce::TextEditor::focusedOutlineColourId, t.accent);
        textEditor.setColour(juce::TextEditor::highlightColourId, t.accent.withAlpha(0.30f));
        textEditor.applyColourToAllText(t.text, true);
        if (liveViewer) liveViewer->repaint();
    }

    void insertFormatTag(const juce::String& tag) {
        auto sel = textEditor.getHighlightedText();
        juce::String openTag = "[" + tag + "]";
        juce::String closeTag = "[/" + tag + "]";
        juce::String def = sel.isNotEmpty() ? sel : "text";

        if (tag == "bold") {
            openTag = "**";
            closeTag = "**";
            if (sel.isEmpty()) def = "bold text";
        } else if (tag == "chord") {
            openTag = "[";
            closeTag = "]";
            if (sel.isEmpty()) def = "C#m7";
        }

        auto fullText = openTag + def + closeTag;
        textEditor.insertTextAtCaret(fullText);
        saveCurrentTabContent();
        if (liveViewer) liveViewer->setContent(textEditor.getText());
    }

    void updateLiveEditModeState() {
        bool isLive = liveModeBtn.getToggleState();
        liveModeBtn.setButtonText(isLive ? "LIVE LOCKED" : "EDIT MODE");
        Fanfare::setButtonRole(liveModeBtn, isLive ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Foh);
        liveModeBtn.repaint();

        liveViewport.setVisible(isLive);
        textEditor.setVisible(!isLive);

        btnBold.setVisible(!isLive);
        btnBlue.setVisible(!isLive);
        btnGreen.setVisible(!isLive);
        btnYellow.setVisible(!isLive);
        btnWhite.setVisible(!isLive);
        btnRed.setVisible(!isLive);
        btnChord.setVisible(!isLive);

        if (isLive && liveViewer) {
            liveViewer->setContent(textEditor.getText());
            liveViewer->setMonospace(engine.getNoteIsMonospace());
            liveViewer->setFontSize(engine.getNoteFontSize());
        }

        resized();
    }

    ~GigNotepadComponent() override {
        saveCurrentTabContent();
        engine.removeNotesListener(this);
    }

    void loadFromEngine() {
        tabs = engine.getNotes();
        if (tabs.empty()) {
            tabs.push_back({ "Chords", "" });
            tabs.push_back({ "Lyrics", "" });
            tabs.push_back({ "Notes", "" });
            engine.setNotes(tabs);
        }
        activeTab = juce::jlimit(0, (int)tabs.size() - 1, engine.getActiveNoteTabIndex());
        fontTypeBtn.setButtonText(engine.getNoteIsMonospace() ? "MONO" : "SANS");

        rebuildTabButtons();
        loadActiveTabContent();
        applyEditorFont();
    }

    void saveCurrentTabContent() {
        if (activeTab >= 0 && activeTab < (int)tabs.size()) {
            tabs[activeTab].content = textEditor.getText();
            engine.setNotes(tabs);
            engine.setActiveNoteTabIndex(activeTab);
        }
    }

    void textEditorTextChanged(juce::TextEditor&) override {
        if (activeTab >= 0 && activeTab < (int)tabs.size()) {
            tabs[activeTab].content = textEditor.getText();
            engine.setNotes(tabs);
        }
    }

    void changeFontSize(float delta) {
        float sz = juce::jlimit(12.0f, 48.0f, engine.getNoteFontSize() + delta);
        engine.setNoteFontSize(sz);
        applyEditorFont();
    }

    void applyEditorFont() {
        float sz = engine.getNoteFontSize();
        if (sz < 12.0f) sz = 20.0f;
        fontSizeLabel.setText(juce::String((int)sz) + " pt", juce::dontSendNotification);

        juce::Font f = engine.getNoteIsMonospace()
            ? juce::Font(juce::FontOptions().withName(juce::Font::getDefaultMonospacedFontName()).withHeight(sz))
            : juce::Font(juce::FontOptions(sz));

        textEditor.setFont(f);
        if (liveViewer) {
            liveViewer->setFontSize(sz);
            liveViewer->setMonospace(engine.getNoteIsMonospace());
        }
    }

    void selectTab(int index) {
        if (index < 0 || index >= (int)tabs.size()) return;
        saveCurrentTabContent();
        activeTab = index;
        engine.setActiveNoteTabIndex(activeTab);
        rebuildTabButtons();
        loadActiveTabContent();
    }

    void loadActiveTabContent() {
        if (activeTab >= 0 && activeTab < (int)tabs.size()) {
            const bool hasPdf = tabs[activeTab].pdfPath.isNotEmpty();
            textEditor.setText(tabs[activeTab].content, false);
            if (liveViewer) liveViewer->setContent(tabs[activeTab].content);
            if (hasPdf) {
                pdfViewer.loadPdf(juce::File(tabs[activeTab].pdfPath), tabs[activeTab].pdfPage);
                int cnt = pdfViewer.getPageCount();
                pdfPageLabel.setText(cnt > 0 ? ("Pg " + juce::String(pdfViewer.getCurrentPage() + 1) + "/" + juce::String(cnt)) : "PDF",
                                     juce::dontSendNotification);
            } else {
                pdfViewer.clear();
            }
            updatePdfVisibility();
        }
    }

    void nextPdfPage() { pdfViewer.nextPage(); }
    void prevPdfPage() { pdfViewer.prevPage(); }

    void updatePdfVisibility() {
        const bool hasPdf = (activeTab >= 0 && activeTab < (int)tabs.size() && tabs[activeTab].pdfPath.isNotEmpty());
        pdfViewer.setVisible(hasPdf);
        pdfPrevBtn.setVisible(hasPdf);
        pdfPageLabel.setVisible(hasPdf);
        pdfNextBtn.setVisible(hasPdf);
        pdfMidiPrevBtn.setVisible(hasPdf);
        pdfMidiNextBtn.setVisible(hasPdf);
        pdfDetachBtn.setVisible(hasPdf);
        if (hasPdf) {
            liveViewport.setVisible(false);
            textEditor.setVisible(false);
        } else {
            bool isLive = liveModeBtn.getToggleState();
            liveViewport.setVisible(isLive);
            textEditor.setVisible(!isLive);
        }
        resized();
    }

    void attachPdfPrompt() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Select PDF Chart / Lead Sheet",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
            "*.pdf");
        juce::Component::SafePointer<GigNotepadComponent> safeThis(this);
        fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto f = fc.getResult();
                if (f.existsAsFile() && safeThis->activeTab >= 0 && safeThis->activeTab < (int)safeThis->tabs.size()) {
                    safeThis->tabs[safeThis->activeTab].pdfPath = f.getFullPathName();
                    safeThis->tabs[safeThis->activeTab].pdfPage = 0;
                    safeThis->engine.setNotes(safeThis->tabs);
                    safeThis->loadActiveTabContent();
                }
            });
    }

    void armPdfMidiLearn(bool isNext) {
        juce::Component::SafePointer<GigNotepadComponent> safeThis(this);
        Fanfare::MidiLearnBus::Target target;
        target.label = isNext ? "PDF Next Page" : "PDF Prev Page";
        target.targetId = isNext ? SetupMidiTriggers::kPdfNextPageKey : SetupMidiTriggers::kPdfPrevPageKey;
        target.onBind = [safeThis, isNext](int cc) {
            if (safeThis == nullptr) return;
            SetupMidiTrigger t;
            t.isProgramChange = false;
            t.number = cc;
            t.channel = 0;
            SetupMidiTriggers::getInstance().setTrigger(
                isNext ? SetupMidiTriggers::kPdfNextPageKey : SetupMidiTriggers::kPdfPrevPageKey, t);
            (isNext ? safeThis->pdfMidiNextBtn : safeThis->pdfMidiPrevBtn).setButtonText(isNext ? ("CC" + juce::String(cc) + ">") : ("<CC" + juce::String(cc)));
        };
        Fanfare::MidiLearnBus::getInstance().arm(std::move(target), this);
    }

    void rebuildTabButtons() {
        tabButtons.clear();
        for (int i = 0; i < (int)tabs.size(); ++i) {
            auto btn = std::make_unique<juce::TextButton>(tabs[i].title);
            btn->setClickingTogglesState(true);
            btn->setToggleState(i == activeTab, juce::dontSendNotification);
            btn->setRadioGroupId(1001);
            Fanfare::setButtonRole(*btn, (i == activeTab) ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);

            int tabIdx = i;
            btn->onClick = [this, tabIdx] {
                selectTab(tabIdx);
            };
            addAndMakeVisible(btn.get());
            tabButtons.push_back(std::move(btn));
        }
        resized();
    }

    void addNewTabPrompt() {
        auto* alert = new juce::AlertWindow("New Tab", "Enter a title for this note tab:", juce::MessageBoxIconType::QuestionIcon);
        alert->addTextEditor("tabName", "Tab " + juce::String(tabs.size() + 1));
        alert->addButton("Add", 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<GigNotepadComponent> safeThis(this);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, alert](int result) {
            std::unique_ptr<juce::AlertWindow> windowDeleter(alert);
            if (safeThis == nullptr) return;
            if (result == 1) {
                juce::String name = alert->getTextEditorContents("tabName").trim();
                if (name.isNotEmpty()) {
                    safeThis->saveCurrentTabContent();
                    safeThis->tabs.push_back({ name, "" });
                    safeThis->activeTab = (int)safeThis->tabs.size() - 1;
                    safeThis->engine.setNotes(safeThis->tabs);
                    safeThis->engine.setActiveNoteTabIndex(safeThis->activeTab);
                    safeThis->rebuildTabButtons();
                    safeThis->loadActiveTabContent();
                }
            }
        }));
    }

    void showTabManagementMenu() {
        juce::PopupMenu menu;
        menu.addItem(1, "Rename Current Tab (" + (activeTab < (int)tabs.size() ? tabs[activeTab].title : "") + ")");
        if (tabs.size() > 1) {
            menu.addItem(2, "Delete Current Tab");
        }
        menu.addSeparator();
        menu.addItem(3, "Clear Tab Contents");

        juce::Component::SafePointer<GigNotepadComponent> safeThis(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&manageTabsBtn), [safeThis](int result) {
            if (safeThis == nullptr) return;
            if (result == 1) {
                safeThis->renameCurrentTabPrompt();
            } else if (result == 2) {
                safeThis->deleteCurrentTab();
            } else if (result == 3) {
                safeThis->textEditor.clear();
                safeThis->saveCurrentTabContent();
                if (safeThis->liveViewer) safeThis->liveViewer->setContent("");
            }
        });
    }

    void renameCurrentTabPrompt() {
        if (activeTab < 0 || activeTab >= (int)tabs.size()) return;
        auto* alert = new juce::AlertWindow("Rename Tab", "Enter new tab title:", juce::MessageBoxIconType::QuestionIcon);
        alert->addTextEditor("tabName", tabs[activeTab].title);
        alert->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<GigNotepadComponent> safeThis(this);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, alert](int result) {
            std::unique_ptr<juce::AlertWindow> windowDeleter(alert);
            if (safeThis == nullptr) return;
            if (result == 1 && safeThis->activeTab >= 0 && safeThis->activeTab < (int)safeThis->tabs.size()) {
                juce::String name = alert->getTextEditorContents("tabName").trim();
                if (name.isNotEmpty()) {
                    safeThis->tabs[safeThis->activeTab].title = name;
                    safeThis->engine.setNotes(safeThis->tabs);
                    safeThis->rebuildTabButtons();
                }
            }
        }));
    }

    void deleteCurrentTab() {
        if (tabs.size() <= 1 || activeTab < 0 || activeTab >= (int)tabs.size()) return;
        tabs.erase(tabs.begin() + activeTab);
        activeTab = juce::jlimit(0, (int)tabs.size() - 1, activeTab);
        engine.setNotes(tabs);
        engine.setActiveNoteTabIndex(activeTab);
        rebuildTabButtons();
        loadActiveTabContent();
    }

    void importFilePrompt() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Import Song Notes / Chords (.md, .txt, .html)",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
            "*.md;*.markdown;*.txt;*.html;*.htm"
        );

        auto folderChooserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
        juce::Component::SafePointer<GigNotepadComponent> safeThis(this);
        fileChooser->launchAsync(folderChooserFlags, [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto file = chooser.getResult();
            if (file.existsAsFile()) {
                juce::String rawText = file.loadFileAsString();
                juce::String ext = file.getFileExtension().toLowerCase();

                juce::String parsedText = rawText;
                if (ext == ".html" || ext == ".htm") {
                    parsedText = safeThis->parseHtmlToStageFormat(rawText);
                }

                if (safeThis->textEditor.getText().trim().isEmpty()) {
                    safeThis->textEditor.setText(parsedText, false);
                    safeThis->saveCurrentTabContent();
                    if (safeThis->liveViewer) safeThis->liveViewer->setContent(parsedText);
                } else {
                    auto* alert = new juce::AlertWindow("Import Note", "How would you like to import '" + file.getFileName() + "'?", juce::MessageBoxIconType::QuestionIcon);
                    alert->addButton("Replace Tab", 1);
                    alert->addButton("New Tab", 2);
                    alert->addButton("Cancel", 0);

                    alert->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, alert, parsedText, file](int res) {
                        std::unique_ptr<juce::AlertWindow> windowDeleter(alert);
                        if (safeThis == nullptr) return;
                        if (res == 1) {
                            safeThis->textEditor.setText(parsedText, false);
                            safeThis->saveCurrentTabContent();
                            if (safeThis->liveViewer) safeThis->liveViewer->setContent(parsedText);
                        } else if (res == 2) {
                            safeThis->saveCurrentTabContent();
                            juce::String tabName = file.getFileNameWithoutExtension();
                            safeThis->tabs.push_back({ tabName, parsedText });
                            safeThis->activeTab = (int)safeThis->tabs.size() - 1;
                            safeThis->engine.setNotes(safeThis->tabs);
                            safeThis->engine.setActiveNoteTabIndex(safeThis->activeTab);
                            safeThis->rebuildTabButtons();
                            safeThis->loadActiveTabContent();
                        }
                    }));
                }
            }
        });
    }

    static juce::String parseHtmlToStageFormat(const juce::String& html) {
        juce::String text = html;

        while (true) {
            int s = text.indexOfIgnoreCase(0, "<script");
            if (s < 0) break;
            int e = text.indexOfIgnoreCase(s, "</script>");
            if (e < 0) break;
            text = text.substring(0, s) + text.substring(e + 9);
        }
        while (true) {
            int s = text.indexOfIgnoreCase(0, "<style");
            if (s < 0) break;
            int e = text.indexOfIgnoreCase(s, "</style>");
            if (e < 0) break;
            text = text.substring(0, s) + text.substring(e + 8);
        }

        for (int h = 1; h <= 6; ++h) {
            juce::String openTag = "<h" + juce::String(h);
            juce::String closeTag = "</h" + juce::String(h) + ">";
            juce::String hash = juce::String::repeatedString("#", h) + " ";

            while (true) {
                int s = text.indexOfIgnoreCase(0, openTag);
                if (s < 0) break;
                int closeTagStart = text.indexOf(s, ">");
                if (closeTagStart < 0) break;
                int e = text.indexOfIgnoreCase(closeTagStart, closeTag);
                if (e < 0) break;

                juce::String headerContent = text.substring(closeTagStart + 1, e);
                text = text.substring(0, s) + "\n\n" + hash + headerContent + "\n" + text.substring(e + closeTag.length());
            }
        }

        text = text.replace("<br>", "\n", true);
        text = text.replace("<br/>", "\n", true);
        text = text.replace("<br />", "\n", true);
        text = text.replace("</p>", "\n\n", true);
        text = text.replace("</div>", "\n", true);
        text = text.replace("</tr>", "\n", true);
        text = text.replace("<li>", "\n- ", true);
        text = text.replace("</li>", "", true);

        text = text.replace("<b>", "**", true);
        text = text.replace("</b>", "**", true);
        text = text.replace("<strong>", "**", true);
        text = text.replace("</strong>", "**", true);
        text = text.replace("<i>", "*", true);
        text = text.replace("</i>", "*", true);
        text = text.replace("<em>", "*", true);
        text = text.replace("</em>", "*", true);
        text = text.replace("<code>", "`", true);
        text = text.replace("</code>", "`", true);

        while (true) {
            int open = text.indexOf(0, "<");
            if (open < 0) break;
            int close = text.indexOf(open, ">");
            if (close < 0) break;
            text = text.substring(0, open) + text.substring(close + 1);
        }

        text = text.replace("&nbsp;", " ");
        text = text.replace("&amp;", "&");
        text = text.replace("&lt;", "<");
        text = text.replace("&gt;", ">");
        text = text.replace("&quot;", "\"");
        text = text.replace("&#39;", "'");
        text = text.replace("&apos;", "'");

        while (text.contains("\n\n\n")) {
            text = text.replace("\n\n\n", "\n\n");
        }

        return text.trim();
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(ThemeManager::get(Theme::Role::panel));
        g.setColour(ThemeManager::get(Theme::Role::sunken));
        g.fillRect(0, 0, getWidth(), 40);

        g.setColour(ThemeManager::get(Theme::Role::border));
        g.drawRect(getLocalBounds(), 1);

        g.setColour(ThemeManager::get(Theme::Role::hairline));
        g.drawLine(0.0f, 40.0f, (float)getWidth(), 40.0f, 1.0f);
        g.drawLine(0.0f, 76.0f, (float)getWidth(), 76.0f, 1.0f);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(10);

        auto topRow = area.removeFromTop(26);
        songTitleLabel.setBounds(topRow.removeFromLeft(94));
        topRow.removeFromLeft(4);

        liveModeBtn.setBounds(topRow.removeFromLeft(96));
        topRow.removeFromLeft(6);

        zoomOutBtn.setBounds(topRow.removeFromLeft(26));
        fontSizeLabel.setBounds(topRow.removeFromLeft(44));
        zoomInBtn.setBounds(topRow.removeFromLeft(26));
        topRow.removeFromLeft(6);

        fontTypeBtn.setBounds(topRow.removeFromLeft(48));
        topRow.removeFromLeft(6);

        importBtn.setBounds(topRow.removeFromLeft(62));
        topRow.removeFromLeft(4);
        attachPdfBtn.setBounds(topRow.removeFromLeft(54));
        topRow.removeFromLeft(6);

        manageTabsBtn.setBounds(topRow.removeFromRight(58));
        topRow.removeFromRight(4);
        addTabBtn.setBounds(topRow.removeFromRight(50));
        topRow.removeFromRight(4);
        helpBtn.setBounds(topRow.removeFromRight(54));

        area.removeFromTop(8);

        auto tabRow = area.removeFromTop(26);

        bool isEditMode = !liveModeBtn.getToggleState();
        if (isEditMode) {
            auto fmtRow = tabRow.removeFromRight(378);
            btnChord.setBounds(fmtRow.removeFromRight(70).reduced(2, 0));
            btnRed.setBounds(fmtRow.removeFromRight(46).reduced(2, 0));
            btnWhite.setBounds(fmtRow.removeFromRight(60).reduced(2, 0));
            btnYellow.setBounds(fmtRow.removeFromRight(58).reduced(2, 0));
            btnGreen.setBounds(fmtRow.removeFromRight(56).reduced(2, 0));
            btnBlue.setBounds(fmtRow.removeFromRight(50).reduced(2, 0));
            btnBold.setBounds(fmtRow.removeFromRight(32).reduced(2, 0));
        }

        int tabCount = (int)tabButtons.size();
        if (tabCount > 0) {
            int tabW = juce::jmin(110, tabRow.getWidth() / tabCount);
            for (auto& btn : tabButtons) {
                btn->setBounds(tabRow.removeFromLeft(tabW).reduced(2, 0));
            }
        }

        area.removeFromTop(6);

        liveViewport.setBounds(area);
        if (liveViewer) {
            liveViewer->setSize(juce::jmax(200, area.getWidth() - 16), liveViewer->getHeight());
            liveViewer->updateContentHeight();
        }
        textEditor.setBounds(area);

        if (pdfViewer.isVisible()) {
            auto pdfBar = area.removeFromTop(26);
            pdfPrevBtn.setBounds(pdfBar.removeFromLeft(34).reduced(1, 0));
            pdfPageLabel.setBounds(pdfBar.removeFromLeft(66));
            pdfNextBtn.setBounds(pdfBar.removeFromLeft(34).reduced(1, 0));
            pdfBar.removeFromLeft(10);
            pdfMidiPrevBtn.setBounds(pdfBar.removeFromLeft(66).reduced(1, 0));
            pdfMidiNextBtn.setBounds(pdfBar.removeFromLeft(66).reduced(1, 0));
            pdfDetachBtn.setBounds(pdfBar.removeFromRight(54).reduced(1, 0));
            area.removeFromTop(4);
            pdfViewer.setBounds(area);
        }
    }

private:
    FanfareEngine& engine;
    std::vector<Fanfare::NoteTab> tabs;
    int activeTab = 0;

    juce::Label songTitleLabel;
    juce::TextButton liveModeBtn;
    juce::TextButton zoomOutBtn;
    juce::TextButton zoomInBtn;
    juce::Label fontSizeLabel;
    juce::TextButton fontTypeBtn;
    juce::TextButton importBtn;
    juce::TextButton attachPdfBtn;
    juce::TextButton addTabBtn;
    juce::TextButton manageTabsBtn;
    juce::TextButton helpBtn{"Help"};

    juce::TextButton btnBold;
    juce::TextButton btnBlue;
    juce::TextButton btnGreen;
    juce::TextButton btnYellow;
    juce::TextButton btnWhite;
    juce::TextButton btnRed;
    juce::TextButton btnChord;

    juce::Viewport liveViewport;
    std::unique_ptr<StageLiveNotesViewer> liveViewer;
    juce::TextEditor textEditor;

    PdfChartViewer pdfViewer;
    juce::TextButton pdfPrevBtn, pdfNextBtn, pdfMidiPrevBtn, pdfMidiNextBtn, pdfDetachBtn;
    juce::Label pdfPageLabel;

    std::vector<std::unique_ptr<juce::TextButton>> tabButtons;
    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GigNotepadComponent)
};
