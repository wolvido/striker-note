#pragma once
#include "glass.h"

#include <windows.h>
#include <richedit.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "preview.h"
#include "embeds.h"
#include "editor_images.h"
#include "graphic.h"

#include "text_buffer.h"

class EditorView;

// One native child and one graphics device context per pane. The document
// view keeps the buffer, layout measurements, selection and scroll anchor.
class EditorSurface {
public:
    EditorSurface() = default;
    EditorSurface(const EditorSurface&) = delete;
    EditorSurface& operator=(const EditorSurface&) = delete;
    ~EditorSurface();
    bool create(HWND parent, HINSTANCE instance);
    void present(EditorView* view);
    glass::Area backdrop=glass::Area::editor;

private:
    friend class EditorView;
    friend struct EditorLayoutTest;
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    bool createTarget();
    void discardTarget();
    HWND window_{};
    EditorView* active_{};
    EditorImages images_;
    unsigned dpi_ = 96;
    Microsoft::WRL::ComPtr<IDWriteFactory> write_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> codeLabelFormat_;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    glass::Layer background_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> linkBrush_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> codeBrush_;
    std::array<Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>,
               static_cast<std::size_t>(CodeColor::count)> syntaxBrushes_;
};

class EditorView {
public:
    static constexpr int sideInset = 32;
    void bind(MarkdownPreview& preview,
                std::function<bool(WPARAM)> wheel, std::function<void()> interrupt,
                std::function<bool(long)> follow, std::function<void()> rail,
                std::function<void()> edited = {}, std::function<bool()> dirty = {});
    ~EditorView();
    HWND window() const { return window_; }
    void load(std::wstring_view source);
    TextBuffer::Snapshot content() const { return buffer_.snapshot(); }
    void setLivePreview(bool enabled);
    void setEmbeds(EmbedMap items);
    const EmbedMap& embeds() const { return embeds_; }
    void setViewportWidth(std::optional<int> pixels);
    void setOffset(double value);
    double offset() const { return offset_; }
    void ensureLayout();
    bool hasLayoutWork() const { return nextPending_ < lines_.size() && !viewportPixels_; }
    void layoutSlice();
    std::wstring_view snapshot();
    using Selection = TextBuffer::Selection;
    Selection saveSelection() const;
    void restoreSelection(Selection saved);
    bool composing() const { return composing_; }
    using WidthPreference=std::function<unsigned(std::optional<unsigned>)>;
    void attachmentWidth(WidthPreference pref) { attachmentWidth_=std::move(pref); }
    void imageLocation(std::filesystem::path root, std::filesystem::path folder) {
        root_ = std::move(root);
        folder_ = std::move(folder);
    }
    void insertLink();
    void addProperty();
    POINT completionAnchor();
    void completeLink(long from, long to, std::wstring_view text);
    bool applyLinks(const std::vector<struct LinkChange>& changes);
    void toggleMarkup(std::wstring_view marker);
    bool shortcut(const MSG& message);

private:
    friend struct EditorLayoutTest;
    friend class EditorSurface;
    void syncViewport();
    void refreshImages();
    LRESULT message(UINT message, WPARAM wParam, LPARAM lParam);
    using TextLayout = Microsoft::WRL::ComPtr<IDWriteTextLayout>;
    // Only wrapped blocks need a separate copy of display inputs. Regular
    // paragraphs can compare their source slices directly across revisions.
    struct BlockMetrics {
        MarkdownBlock::Kind kind;
        unsigned depth;
        bool title, foldable, numberedWithoutCheckbox;
        std::wstring text;
        std::vector<BlockText::Run> runs;
    };
    struct Line {
        long start;
        long end;
        float top;
        float bottom;
        std::size_t block = std::wstring::npos;
        std::size_t row = 0;
        int heading = 0;
        std::optional<std::size_t> paragraph;
        std::optional<BlockText> formatted{};
        float height = lineHeight;
        bool pending = false;
        std::unique_ptr<BlockMetrics> metrics{};
        const MarkdownBlock* nested = nullptr;
        const EmbedRow* embedded = nullptr;
        std::shared_ptr<Graphic> graphic{};
        long foldEnd=-1;
        std::wstring diagram{};
        bool drawing() const { return graphic || !diagram.empty(); }
    };
    struct Cell {
        TextLayout layout;
        const BlockText* content = nullptr;
        float left = 0;
        float width = 0;
    };
    struct Caret {
        float x;
        float y;
        float height;
    };

    void paint();
    TextLayout makeLayout(const Line& line) const;
    bool fitsOneLine(std::wstring_view content) const;
    bool rowNeedsMeasurement(const Line& line) const;
    float compactFenceHeight(const Line& line) const;
    float measureRow(const std::vector<Cell>& cells) const;
    void prepareRows(std::vector<Line> previous, std::wstring_view oldText,
                     long oldReveal, bool widthChanged);
    bool canReuse(const Line& line, const Line& old, std::wstring_view oldText, long oldReveal) const;
    void measure(std::size_t index);
    void positionRows(std::size_t first);
    void measureViewport();
    bool measureBand(std::size_t start, bool backwards, float extent);
    void restoreViewport(std::size_t anchor, float inset, bool bottom);
    bool atBottom() const;
    const std::vector<Cell>& lineLayout(std::size_t index);
    std::vector<Cell> layoutCells(Line& line) const;
    std::vector<Cell> layoutContent(Line& line, float width) const;
    float nestingInset(const Line& line) const;
    Cell layoutCell(const BlockText& text, float left, float width, int heading,
                    ColumnAlignment align, bool wrap, bool monospace = false) const;
    void rebuildPreview(const std::vector<Line>& previous, std::wstring_view previousText);
    void drawDecoration(const Line& line, const std::vector<Cell>& cells, float y);
    void drawInlineBackgrounds(const Cell& cell, float y);
    void updateCodeColors();
    void drawCell(const Cell& cell, float y, COLORREF tint);
    COLORREF textColor(const Line& line) const;
    const MarkdownBlock* blockOf(const Line& line) const;
    static UINT32 displayPosition(const Cell& cell, const Line& line, long source);
    static long sourcePosition(const Cell& cell, const Line& line, UINT32 display);
    bool toggleAt(float x, float y);
    bool copyCodeAt(float x, float y);
    bool typeBacktick();
    bool continueList();
    bool moveTableCell(bool backwards);
    bool editGrid(TableAction action);
    bool enterTableRow();
    bool moveProperty(bool backwards);
    bool clearEdgeCell(Selection range);
    std::size_t lineAt(float y) const;
    std::size_t lineFor(long position) const;
    long hit(float x, float y);
    Caret caretAt(long position);
    CHARRANGE selection() const;
    long caretPosition() const;
    void select(long anchor, long position);
    void revealCaret();
    void keyboard(WPARAM key, LPARAM flags);
    void selectionChanged();
    void edited(Selection replaced);
    bool updateLine(Selection replaced);
    void describeParagraph(Line& row, std::size_t index) const;
    void replace(std::wstring_view text, TextBuffer::Action action = TextBuffer::Action::single,
                 long caretAfter = -1);
    void erase(bool forward, bool word);
    void insertAttachments(HANDLE files,HBITMAP bitmap);
    void paste();
    void updateRail();
    void pointer(LPARAM position, bool extend, bool word);
    bool imageAt(float x,float y) const;
    void contextMenu(LPARAM position);
    bool commitComposition();
    bool copyText(const std::wstring& text) const;
    bool copySelection();
    float scale() const { return dpi_ / 96.0f; }
    float viewportWidth() const { return viewportPixels_ ? *viewportPixels_ / scale() : width_; }
    float page() const { return std::max(0.0f, height_ - topInset - bottomInset); }

    static constexpr float fontSize = 17.0f;
    static constexpr float lineHeight = 24.0f;
    static constexpr float topInset = 7.0f;
    static constexpr float bottomInset = 12.0f;
    WidthPreference attachmentWidth_;
    std::filesystem::path root_, folder_;
    EditorSurface* surface_{};
    HWND window_{};
    TextBuffer buffer_;
    std::function<void()> edited_;
    std::function<bool()> dirty_;
    wchar_t highSurrogate_{};
    std::function<bool(WPARAM)> wheel_;
    std::function<void()> interrupt_;
    std::function<bool(long)> follow_;
    std::function<void()> rail_;
    TextBuffer::Snapshot rendered_;
    std::wstring_view text_;
    std::vector<Line> lines_;
    std::unordered_map<std::size_t, std::vector<Cell>> layouts_;
    MarkdownPreview* preview_{};
    MarkdownPreview::Reveal revealed_;
    EmbedMap embeds_;
    std::optional<EmbedMap> pendingEmbeds_;
    float width_ = 0;
    std::optional<int> viewportPixels_;
    float height_ = 0;
    static constexpr float inset_ = sideInset;
    float layoutWidth_ = 1;
    unsigned dpi_ = 96;
    double offset_ = 0;
    bool composing_ = false;
    float preferredX_ = -1;
    bool needsText_ = true;
    bool needsLayout_ = true;
    bool needsSelection_ = false;
    std::size_t nextPending_ = 0;
    bool live_ = false;
    std::map<long,long> folded_;
    void projectFolds();
    bool foldAt(float x,float y);
    std::optional<long> linkHit(float x,float y);
    std::optional<long> clickedLink_;
    bool dragging_ = false;
    bool caretOn_ = true;
};
