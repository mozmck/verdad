#ifndef VERDAD_HTML_WIDGET_H
#define VERDAD_HTML_WIDGET_H

#include <FL/Fl_Widget.H>
#include <FL/Fl_Scrollbar.H>
// Save and undefine X11 True/False macros that conflict with litehtml
#ifdef True
#define _SAVED_X11_TRUE True
#undef True
#endif
#ifdef False
#define _SAVED_X11_FALSE False
#undef False
#endif

#include <litehtml.h>
#include <litehtml/render_item.h>

// Restore X11 True/False macros
#ifdef _SAVED_X11_TRUE
#define True _SAVED_X11_TRUE
#undef _SAVED_X11_TRUE
#endif
#ifdef _SAVED_X11_FALSE
#define False _SAVED_X11_FALSE
#undef _SAVED_X11_FALSE
#endif
#include <array>
#include <string>
#include <functional>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace verdad {

/// FLTK widget that renders XHTML content using litehtml.
/// Implements litehtml::document_container for drawing with FLTK.
class HtmlWidget : public Fl_Widget, public litehtml::document_container {
public:
    struct Snapshot {
        std::shared_ptr<void> doc;
        std::string html;
        std::string baseUrl;
        int scrollX = 0;
        int scrollY = 0;
        int contentWidth = 0;
        int contentHeight = 0;
        int renderWidth = 0;
        bool hScrollbarVisible = false;
        bool scrollbarVisible = false;
        bool valid = false;
    };

    struct SelectionInfo {
        bool hasSelection = false;
        std::string text;
        std::string wholeWordText;
        bool startsInsideWord = false;
        bool endsInsideWord = false;
        int startVerse = 0;
        int endVerse = 0;
    };

    HtmlWidget(int X, int Y, int W, int H, const char* label = nullptr);
    ~HtmlWidget() override;

    /// Set HTML content to display
    void setHtml(const std::string& html, const std::string& baseUrl = "");

    /// Set the master CSS stylesheet
    void setMasterCSS(const std::string& css);

    /// Set runtime CSS overrides (applied after master CSS).
    void setStyleOverrideCss(const std::string& css);

    /// Enable or disable horizontal scrolling for overflow content.
    void setAllowHorizontalScroll(bool allow);

    /// Toggle a CSS class on up to two elements by id and rerender once.
    void updateElementClassById(const std::string& removeId,
                                const std::string& addId,
                                const std::string& className,
                                bool relayout = true);

    /// Replace inline style on up to two elements by id and rerender once.
    void updateElementStyleById(const std::string& removeId,
                                const std::string& removeStyle,
                                const std::string& addId,
                                const std::string& addStyle,
                                bool relayout = true);

    /// Add or remove an inline style snippet on an element subtree by id.
    void updateElementTreeStyleSnippetById(const std::string& removeId,
                                           const std::string& addId,
                                           const std::string& styleSnippet,
                                           bool relayout = true);

    /// Toggle a CSS class and style snippet on up to two elements in one render pass.
    void updateElementClassAndStyleSnippetById(const std::string& removeId,
                                               const std::string& addId,
                                               const std::string& className,
                                               const std::string& styleSnippet,
                                               bool relayout = true);

    /// Scroll to a named anchor
    void scrollToAnchor(const std::string& anchor);

    /// Scroll to top
    void scrollToTop();

    /// Get current scroll position
    int scrollY() const { return scrollY_; }

    /// Set vertical scroll position (clamped to content range).
    void setScrollY(int y);

    /// Current rendered document height in pixels.
    int contentHeight() const { return contentHeight_; }

    /// Current viewport height excluding visible scrollbars.
    int viewportHeightPixels() const;

    /// Return the top document-space Y position for an element id, or -1.
    int elementTopById(const std::string& id) const;

    /// Get currently loaded HTML fragment.
    const std::string& currentHtml() const { return currentHtml_; }

    /// Capture current rendered state (copy).
    Snapshot captureSnapshot() const;

    /// Move current rendered state out of the widget.
    Snapshot takeSnapshot();

    /// Restore rendered state snapshot.
    void restoreSnapshot(const Snapshot& snapshot);

    /// Restore rendered state snapshot (move).
    void restoreSnapshot(Snapshot&& snapshot);

    /// Copy the current text selection to the clipboard.
    bool copySelectionToClipboard();

    /// Return the current text selection with word-boundary and verse metadata.
    SelectionInfo selectionInfo() const;

    /// Return the verse number under the given widget-space point, if any.
    int verseAtScreenPoint(int screenX, int screenY) const;

    /// Handle widget geometry updates and rerender on resize.
    void resize(int X, int Y, int W, int H) override;

    // Callbacks
    using LinkCallback = std::function<void(const std::string& url)>;
    using ScrollCallback = std::function<void(int scrollY)>;
    using HoverCallback = std::function<void(const std::string& word,
                                              const std::string& href,
                                              const std::string& strong,
                                              const std::string& morph,
                                              const std::string& module,
                                              int x, int y)>;
    using ContextCallback = std::function<void(const std::string& word,
                                                const std::string& href,
                                                const std::string& strong,
                                                const std::string& morph,
                                                const std::string& module,
                                                int x, int y)>;

    void setLinkCallback(LinkCallback cb) { linkCallback_ = std::move(cb); }
    void setScrollCallback(ScrollCallback cb) { scrollCallback_ = std::move(cb); }
    void setHoverCallback(HoverCallback cb) { hoverCallback_ = std::move(cb); }
    void setContextCallback(ContextCallback cb) { contextCallback_ = std::move(cb); }

    // --- litehtml::document_container interface ---
    litehtml::uint_ptr create_font(const litehtml::font_description& descr,
                                    const litehtml::document* doc,
                                    litehtml::font_metrics* fm) override;
    void delete_font(litehtml::uint_ptr hFont) override;
    litehtml::pixel_t text_width(const char* text, litehtml::uint_ptr hFont) override;
    void draw_text(litehtml::uint_ptr hdc, const char* text,
                   const litehtml::draw_text_opt& opt) override;
    litehtml::pixel_t pt_to_px(float pt) const override;
    litehtml::pixel_t get_default_font_size() const override;
    const char* get_default_font_name() const override;
    void draw_list_marker(litehtml::uint_ptr hdc,
                          const litehtml::list_marker& marker,
                          const litehtml::clipping* clip) override;
    litehtml::uint_ptr load_image(const std::string& src,
                                  const std::string& baseurl,
                                  bool redraw_on_ready) override;
    void get_image_size(litehtml::uint_ptr image_id,
                        litehtml::size& sz) override;
    void draw_solid_fill(litehtml::uint_ptr hdc,
                         const litehtml::background_layer& layer,
                         const litehtml::web_color& color,
                         const litehtml::clipping* clip) override;
    void draw_image(litehtml::uint_ptr hdc,
                    const litehtml::background_layer& layer,
                    litehtml::uint_ptr image_id,
                    const litehtml::clipping* clip) override;
    void draw_linear_gradient(litehtml::uint_ptr hdc,
                              const litehtml::background_layer& layer,
                              const litehtml::background_layer::linear_gradient& gradient,
                              const litehtml::clipping* clip) override;
    void draw_radial_gradient(litehtml::uint_ptr hdc,
                              const litehtml::background_layer& layer,
                              const litehtml::background_layer::radial_gradient& gradient,
                              const litehtml::clipping* clip) override;
    void draw_conic_gradient(litehtml::uint_ptr hdc,
                             const litehtml::background_layer& layer,
                             const litehtml::background_layer::conic_gradient& gradient,
                             const litehtml::clipping* clip) override;
    void draw_borders(litehtml::uint_ptr hdc,
                      const litehtml::borders& borders,
                      const litehtml::position& draw_pos,
                      bool root,
                      const litehtml::clipping* clip) override;
    void draw_combobox_marker(litehtml::uint_ptr hdc,
                              const litehtml::position& pos,
                              const litehtml::web_color& color,
                              const litehtml::clipping* clip) override;
    void draw_checkbox(litehtml::uint_ptr hdc,
                       const litehtml::position& pos,
                       bool checked,
                       bool disabled,
                       const litehtml::clipping* clip) override;
    void draw_radio(litehtml::uint_ptr hdc,
                    const litehtml::position& pos,
                    bool checked,
                    bool disabled,
                    const litehtml::clipping* clip) override;
    void set_caption(const char* caption) override;
    void set_base_url(const char* base_url) override;
    void link(const std::shared_ptr<litehtml::document>& doc,
              const litehtml::element::ptr& el) override;
    void on_anchor_click(const char* url,
                         const litehtml::element::ptr& el) override;
    void on_mouse_event(const litehtml::element::ptr& el,
                        litehtml::mouse_event event) override;
    void set_cursor(const char* cursor) override;
    void transform_text(std::string& text,
                        litehtml::text_transform tt) override;
    void import_css(std::string& text, const std::string& url,
                    std::string& baseurl) override;
    void get_viewport(litehtml::position& viewport) const override;
    std::shared_ptr<litehtml::element> create_element(
        const char* tag_name,
        const litehtml::string_map& attributes,
        const std::shared_ptr<litehtml::document>& doc) override;
    void get_media_features(litehtml::media_features& media) const override;
    void get_language(std::string& language,
                      std::string& culture) const override;

protected:
    void draw(void) override;
    int handle(int event) override;

private:
    std::shared_ptr<litehtml::document> doc_;
    std::string masterCSS_;
    std::string styleOverrideCSS_;
    std::shared_ptr<litehtml::css> masterStylesheet_;
    std::shared_ptr<litehtml::css> userStylesheet_;
    bool masterCssNeedsDocument_ = false;
    bool userCssNeedsDocument_ = false;
    std::string currentHtml_;
    std::string baseUrl_;
    int scrollX_ = 0;
    int scrollY_ = 0;
    int contentWidth_ = 0;
    int contentHeight_ = 0;
    int lastRenderWidth_ = 0;
    bool allowHorizontalScroll_ = false;
    bool isParallel_ = false;

    // Font cache
    struct FontInfo {
        Fl_Font flFont;
        int size;
        int weight;
        bool italic;
        int decorationLine;
    };
    struct CachedFont {
        FontInfo info;
        litehtml::font_metrics metrics;
        // Cached single-character widths used when building text fragments.
        mutable std::array<int, 128> asciiWidths;
        mutable std::unordered_map<std::uint32_t, int> utf8Widths;
        CachedFont() { asciiWidths.fill(-1); }
    };
    std::map<litehtml::uint_ptr, std::shared_ptr<const CachedFont>> fonts_;
    const CachedFont* activeFltkFont_ = nullptr;
    litehtml::uint_ptr nextFontId_ = 1;
    size_t textWidthCacheHits_ = 0;
    size_t textWidthCacheMisses_ = 0;
    size_t textWidthCacheStores_ = 0;
    size_t textWidthCacheStoreSkips_ = 0;

    // Scrollbar
    Fl_Scrollbar* scrollbar_;
    Fl_Scrollbar* hScrollbar_;

    // Callbacks
    LinkCallback linkCallback_;
    ScrollCallback scrollCallback_;
    HoverCallback hoverCallback_;
    ContextCallback contextCallback_;
    std::string pendingLinkUrl_;
    bool linkCallbackScheduled_ = false;
    bool reflowScheduled_ = false;

    // Mouse tracking
    std::string lastHoverWord_;
    std::string lastHoverHref_;
    std::string lastHoverStrong_;
    std::string lastHoverMorph_;
    std::string lastHoverModule_;
    std::string lastHoverTitle_;
    /// The cursor that this widget set since the mouse came in.
    std::optional<Fl_Cursor> shownCursor_;

    // Where one character is drawn, relative to its fragment.
    struct CharSpan {
        int left = 0;
        int right = 0;
        // First character after this one and the marks attached to it.
        int next = 0;
        bool rtl = false;
    };

    struct TextFragment {
        std::string text;
        // Document-space position. Convert to/from widget coordinates at the
        // call site by applying the current scroll offset.
        litehtml::position pos;
        std::vector<int> byteOffsets;
        std::vector<int> xOffsets;
        // One per character, only for right-to-left text.
        std::vector<CharSpan> bidiSpans;
        // litehtml placed this piece among right-to-left text.
        bool insideRtl = false;
        bool rtl = false;
        int parallelColumn = -1;

        CharSpan charSpan(int index) const {
            if (!bidiSpans.empty()) return bidiSpans[static_cast<size_t>(index)];
            const size_t at = static_cast<size_t>(index);
            return {xOffsets[at], xOffsets[at + 1], index + 1, false};
        }
    };

    // Precomputed parallel column boundaries for the current layout.
    struct ParallelColumnBoundary {
        int xStart;   // inclusive, document-space
        int xEnd;     // exclusive, document-space
        int column;
    };
    mutable std::vector<ParallelColumnBoundary> parallelColumnBoundaries_;
    mutable bool parallelBoundariesComputed_ = false;

    struct SelectionPoint {
        int fragmentIndex = -1;
        int charIndex = 0;
        bool valid = false;
    };

    std::vector<TextFragment> textFragments_;

    void selectFltkFont(const CachedFont& font);
    SelectionPoint selectionAnchor_;
    SelectionPoint selectionFocus_;
    int selectionParallelColumn_ = -1;
    bool selecting_ = false;
    bool dragSelecting_ = false;
    int selectionStartX_ = 0;
    int selectionStartY_ = 0;

    /// Render the document at the current widget size
    void renderDocument();

    /// Apply current scrollbar visibility/layout without rerendering the document.
    void applyScrollbarState(bool needVertical, bool needHorizontal);

    /// Shows or hides a scroll bar without closing a tooltip.
    void showScrollbar(Fl_Scrollbar* bar, bool shown);

    /// Sets the cursor of the window, if it isn't that one already.
    void showCursor(Fl_Cursor cursor);

    /// Update scrollbar range
    void updateScrollbar(bool layoutFresh = false);

    /// Static scrollbar callback
    static void scrollbarCallback(Fl_Widget* w, void* data);
    static void hScrollbarCallback(Fl_Widget* w, void* data);

    /// Deferred link dispatch callback to avoid mutating the document inside litehtml click handling.
    static void dispatchDeferredLink(void* data);

    /// Deferred document reflow callback used to coalesce rapid resize events.
    static void dispatchDeferredReflow(void* data);

    void notifyScrollChanged(int oldScrollY);
    void populateTextFragmentMetrics(TextFragment& fragment,
                                     litehtml::uint_ptr hFont);
    /// Locate the characters of a fragment containing right-to-left text.
    static void populateBidiSpans(TextFragment& fragment);
    void rebuildTextFragments();
    int findTextFragmentForDrawRun(const TextFragment& fragment) const;

    /// Map an FLTK font from a face name
    Fl_Font mapFont(const char* faceName, int weight, bool italic);

    void clearSelection();
    int viewportWidth() const;
    int viewportHeight() const;
    void setScrollX(int x);
    bool isParallelDocument() const;
    void buildParallelColumnBoundaries() const;
    int parallelColumnAtDocumentX(int docX) const;
    bool hasSelection() const;
    bool isWordCharAt(int fragmentIndex, int charIndex) const;
    SelectionPoint hitTestSelectionPoint(int screenX,
                                         int screenY,
                                         int requiredParallelColumn = -1) const;
    bool fragmentSelectionRange(int fragmentIndex, int& startChar, int& endChar) const;
    bool selectionPointLess(const SelectionPoint& lhs, const SelectionPoint& rhs) const;
    bool selectionPointEqual(const SelectionPoint& lhs, const SelectionPoint& rhs) const;
    int fragmentParallelColumn(int fragmentIndex) const;
    bool fragmentMatchesSelectionColumn(int fragmentIndex) const;
    SelectionPoint nextSelectionPoint(const SelectionPoint& point) const;
    SelectionPoint previousSelectionPoint(const SelectionPoint& point) const;
    bool screenPointForSelectionBoundary(const SelectionPoint& point,
                                         bool preferPreviousChar,
                                         int& screenX,
                                         int& screenY) const;
    std::string selectedTextBetween(SelectionPoint start, SelectionPoint end) const;
    bool hitTextFragmentAtPoint(int screenX, int screenY,
                                int& fragmentIndex, int& charIndex) const;
    std::string fragmentWordAt(int fragmentIndex, int charIndex) const;
    std::string wordAtScreenPoint(int screenX, int screenY) const;
    std::string selectedText() const;
};

} // namespace verdad

#endif // VERDAD_HTML_WIDGET_H
