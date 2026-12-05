#include <sdk.h>

#include "context_panel.h"

#include <wx/button.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <cbeditor.h>
#include <cbstyledtextctrl.h>
#include <editormanager.h>
#include <manager.h>

#include <configmanager.h>
#include <editormanager.h>
#include <editorcolourset.h>

#include <wx/wxscintilla.h>

// scintilla lexer id for C/C++ (same numeric value in wxScintilla and Sci_Position)
#define CTX_LEX_CPP 3
// line-number margin (same slot as the main editor's C_LINE_MARGIN in cbeditor.cpp)
#define CTX_LINE_MARGIN 0

ContextPanel::ContextPanel(wxWindow* parent)
    : wxPanel(parent, wxID_ANY)
{
    wxBoxSizer* top = new wxBoxSizer(wxVERTICAL);
    wxBoxSizer* row = new wxBoxSizer(wxHORIZONTAL);

    m_info = new wxStaticText(this, wxID_ANY,
                              _("Click a symbol in the editor to show its context here."));
    m_openBtn = new wxButton(this, wxID_ANY, _("&Open file"));
    m_openBtn->Enable(false);

    row->Add(m_info, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
    row->Add(m_openBtn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);

    m_code = new cbStyledTextCtrl(this, wxID_ANY);
    m_code->SetReadOnly(true);
    // Margin 0 shows the *original* file's line numbers (same slot as the main
    // editor's C_LINE_MARGIN). A plain number margin would count from 1 inside the
    // snippet, so it is a text margin we fill line by line, styled like the
    // line-number style so it looks exactly like the main editor's margin.
    // Margin 0 shows the *original* file's line numbers (same slot as the main
    // editor's C_LINE_MARGIN). A plain number margin would count from 1 inside the
    // snippet, so it is a text margin filled line by line by FillLineNumberMargin();
    // the style offset makes it render with the line-number style (same font and
    // colours as the main editor's margin).
    m_code->SetMarginType(CTX_LINE_MARGIN, wxSCI_MARGIN_TEXT);
    m_code->SetMarginMask(CTX_LINE_MARGIN, 0);
    m_code->SetMarginSensitive(CTX_LINE_MARGIN, false);
    m_code->MarginSetStyleOffset(wxSCI_STYLE_LINENUMBER);
    ApplyCppStyles();
    top->Add(row, 0, wxEXPAND | wxTOP | wxBOTTOM, 2);
    top->Add(m_code, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 2);
    SetSizer(top);

    m_code->Bind(wxEVT_LEFT_DCLICK, &ContextPanel::OnSnippetDClick, this);
    m_openBtn->Bind(wxEVT_BUTTON, &ContextPanel::OnOpenFile, this);
}

void ContextPanel::RefreshStyles()
{
    // The lexer may already have text: re-applying styles re-colours it in place.
    ApplyCppStyles();
}

/*static*/ bool ContextPanel::FollowEditorAppearance()
{
    return Manager::Get()->GetConfigManager(_T("context_plugin"))
               ->ReadBool(_T("/follow_editor_appearance"), true);
}

void ContextPanel::ApplyCppStyles()
{
    // Mirror the main editor: same font (ConfigManager "/font"), same colour theme
    // (EditorManager's EditorColourSet, i.e. whatever the user picked in
    // Settings -> Editor -> Syntax Highlighting), same full keyword sets from
    // lexer_cpp.xml. If the option is off, fall back to a fixed light theme.
    m_code->SetCodePage(wxSCI_CP_UTF8);

    if (FollowEditorAppearance())
    {
        // The EditorManager owns the live theme the editors use (always current,
        // no XML re-parsing). Fall back to the built-in theme only if it is missing.
        EditorColourSet* theme = Manager::Get()->GetEditorManager()->GetColourSet();
        const HighlightLanguage lang = theme ? theme->GetHighlightLanguage(_T("C/C++")) : HL_NONE;
        if (lang != HL_NONE)
        {
            // font: identical to cbEditor::InternalSetEditorStyleBeforeFileOpen.
            // Set it on STYLE_DEFAULT *before* Apply(): Apply() calls StyleClearAll(),
            // which copies the default style (incl. font) onto every lexer style.
            ConfigManager* mgr = Manager::Get()->GetConfigManager(_T("editor"));
            wxFont font(10, wxFONTFAMILY_MODERN, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL);
            const wxString fontstring = mgr->Read(_T("/font"), wxEmptyString);
            if (!fontstring.IsEmpty())
            {
                wxNativeFontInfo nfi;
                if (nfi.FromString(fontstring))
                    font.SetNativeFontInfo(nfi);
            }
            m_code->StyleSetFont(wxSCI_STYLE_DEFAULT, font);
            m_code->SetTabWidth(mgr->ReadInt(_T("/tab_size"), 4));

            // colours + full keyword sets + lexer id; colourise now (text may already be shown)
            theme->Apply(lang, m_code, false, true);
            // The text margin (line numbers) is rendered with wxSCI_STYLE_LINENUMBER's
            // font and Scintilla grows the line height to fit it, so make sure that
            // style carries exactly the editor font (Apply() only sets its colours).
            m_code->StyleSetFont(wxSCI_STYLE_LINENUMBER, font);
            UpdateLineNumberMargin();
            return;
        }
    }

    m_code->StyleClearAll();
    m_code->SetLexer(CTX_LEX_CPP);

    // light theme, monospace-ish
    m_code->StyleSetForeground(wxSCI_STYLE_DEFAULT, wxColour(0, 0, 0));
    m_code->StyleSetBackground(wxSCI_STYLE_DEFAULT, *wxWHITE);
    m_code->StyleClearAll();

    m_code->StyleSetForeground(wxSCI_STYLE_LINENUMBER, wxColour(0, 128, 128));
    m_code->StyleSetBackground(wxSCI_STYLE_LINENUMBER, *wxWHITE);

    m_code->StyleSetForeground(wxSCI_C_COMMENT, wxColour(0, 128, 0));
    m_code->StyleSetForeground(wxSCI_C_COMMENTLINE, wxColour(0, 128, 0));
    m_code->StyleSetForeground(wxSCI_C_COMMENTDOC, wxColour(0, 128, 0));
    m_code->StyleSetForeground(wxSCI_C_NUMBER, wxColour(160, 60, 20));
    m_code->StyleSetForeground(wxSCI_C_STRING, wxColour(160, 60, 170));
    m_code->StyleSetForeground(wxSCI_C_CHARACTER, wxColour(160, 60, 170));
    m_code->StyleSetForeground(wxSCI_C_WORD, wxColour(0, 0, 190));
    m_code->StyleSetBold(wxSCI_C_WORD, true);
    m_code->StyleSetForeground(wxSCI_C_OPERATOR, wxColour(70, 70, 70));
    m_code->StyleSetForeground(wxSCI_C_GLOBALCLASS, wxColour(120, 60, 130));

    // C keywords
    m_code->SetKeyWords(0,
        _T("alignas alignof and and_eq asm auto bool break case catch char char8_t char16_t "
           "char32_t class compl concept const consteval constexpr constinit const_cast "
           "continue co_await co_return co_yield decltype default delete do double dynamic_cast "
           "else enum explicit export extern false float for friend goto if inline int long "
           "mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected "
           "public register reinterpret_cast requires return short signed sizeof static "
           "static_assert static_cast struct switch template this thread_local throw true try "
           "typedef typeid typename union unsigned using virtual void volatile wchar_t while "
           "xor xor_eq"));
    m_code->SetKeyWords(1,
        _T("NULL"));
    UpdateLineNumberMargin();
}

void ContextPanel::FillLineNumberMargin()
{
    // Text margin: write the original file line number on every snippet line. The
    // style is taken from the margin's style offset (wxSCI_STYLE_LINENUMBER), so
    // every line is rendered with the same font and the line height stays uniform.
    const int lines = m_code->GetLineCount();
    for (int line = 0; line < lines; ++line)
        m_code->MarginSetText(line, wxString::Format(_T("%d"), m_snippetStartLine0 + line + 1));
    UpdateLineNumberMargin();
}

void ContextPanel::UpdateLineNumberMargin()
{
    // Same rules as cbEditor::SetLineNumberColWidth: the margin is switched off by
    // /show_line_numbers, and its width is either derived from the number of digits
    // actually needed (/margin/dynamic_width) or fixed to /margin/width_chars.
    ConfigManager* mgr = Manager::Get()->GetConfigManager(_T("editor"));
    if (!FollowEditorAppearance() || !mgr->ReadBool(_T("/show_line_numbers"), true))
    {
        m_code->SetMarginWidth(CTX_LINE_MARGIN, 0);
        return;
    }

    // Width in pixels of one digit, measured with the line-number style's font.
    const int digitWidth = m_code->TextWidth(wxSCI_STYLE_LINENUMBER, _T("9"));
    int width;
    if (mgr->ReadBool(_T("/margin/dynamic_width"), false))
    {
        // digits needed for the last line number shown in the snippet (and never less
        // than the main editor would use for a 1-2 digit file, so short snippets
        // don't end up with a hairline margin).
        int lastNumber = m_code->GetLineCount() + m_snippetStartLine0;
        if (lastNumber < 1)
            lastNumber = 1;
        int digits = 1;
        while (lastNumber >= 10)
        {
            lastNumber /= 10;
            ++digits;
        }
        width = digits * digitWidth + static_cast<int>(digitWidth * 0.75);
    }
    else
    {
        const int charsWidth = mgr->ReadInt(_T("/margin/width_chars"), 6);
        width = static_cast<int>(digitWidth * (0.75 + charsWidth));
    }
    m_code->SetMarginWidth(CTX_LINE_MARGIN, width);
}

void ContextPanel::EnsureVisible()
{
    // The panel is an AUI pane managed by the main frame. Ask the frame to show it
    // (no-op if already visible) so a hidden pane reappears when a symbol is resolved.
    CodeBlocksDockEvent evt(cbEVT_SHOW_DOCK_WINDOW);
    evt.pWindow = this;
    Manager::Get()->ProcessEvent(evt);
}

void ContextPanel::ShowResult(const wxString& symbol, const wxString& filePath, int line0based,
                              const wxString& kindLabel, const wxString& snippet,
                              int snippetStartLine0based)
{
    m_symbol = symbol;
    m_file = filePath;
    m_line0 = line0based;
    m_snippetStartLine0 = snippetStartLine0based;

    wxString shortPath = filePath;
    shortPath.Replace(_T("\\"), _T("/"));

    m_info->SetLabel(wxString::Format(_T("%s  -  %s  (%s:%d)"),
                                      symbol, kindLabel, shortPath, line0based + 1));
    m_info->GetParent()->Layout();

    // Pick up font/colour changes the user may have made in Settings -> Editor
    // since the last result (cheap: the theme is the EditorManager's live object).
    RefreshStyles();

    m_code->SetReadOnly(false);
    m_code->SetText(snippet);
    m_code->SetReadOnly(true);
    FillLineNumberMargin();
    m_code->GotoLine(line0based - snippetStartLine0based);
    m_code->ScrollToLine(line0based - snippetStartLine0based);
    m_openBtn->Enable(!m_file.empty());
    EnsureVisible();
}

void ContextPanel::ShowMessage(const wxString& msg)
{
    m_symbol.clear();
    m_file.clear();
    m_line0 = -1;
    m_snippetStartLine0 = -1;
    m_info->SetLabel(msg);
    m_info->GetParent()->Layout();

    m_code->SetReadOnly(false);
    m_code->ClearAll();
    m_code->SetReadOnly(true);
    UpdateLineNumberMargin();
    m_openBtn->Enable(false);
}

int ContextPanel::SnippetToOriginalLine(int snippetLine) const
{
    if (m_snippetStartLine0 < 0)
        return -1;
    return m_snippetStartLine0 + snippetLine;
}

void ContextPanel::OnSnippetDClick(wxMouseEvent& e)
{
    if (!m_file.empty() && m_line0 >= 0)
    {
        const int dclickLine = m_code->LineFromPosition(m_code->GetCurrentPos());
        const int origLine = SnippetToOriginalLine(dclickLine);
        if (origLine >= 0)
        {
            cbEditor* eb = Manager::Get()->GetEditorManager()->Open(m_file);
            if (eb)
            {
                eb->GotoLine(origLine);
                eb->Activate();
            }
        }
    }
    e.Skip();
}

void ContextPanel::OnOpenFile(wxCommandEvent& e)
{
    if (!m_file.empty() && m_line0 >= 0)
    {
        cbEditor* eb = Manager::Get()->GetEditorManager()->Open(m_file);
        if (eb)
        {
            eb->GotoLine(m_line0);
            eb->Activate();
        }
    }
}
