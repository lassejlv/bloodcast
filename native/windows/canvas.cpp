#include "canvas.h"
#include <algorithm>
#include <commctrl.h>
#include <functional>
#include <math.h>
#include <shellapi.h>
#include <uiautomation.h>
#include <windowsx.h>

static const float Width = PanelWidth, Height = PanelBody;
static const float SplitWidth = 282, SideWidth = 226, Inset = 16;
static const float CellGap = 8, CellInset = 17, CellHeader = 37;
static const int CellsPerRow = 8;

struct Piece {
    enum Kind { Text, Picture, Fill, Stroke } kind;
    Box area;
    Rgba color;
    float radius = 0;
    ComPtr<IDWriteTextLayout> text;
    std::vector<std::pair<DWRITE_TEXT_RANGE, Rgba>> tints;
    Source source;
    bool cover = false;
    unsigned painted = 0;
};
struct Spot { Box area; std::wstring link, tip; };
// A row, tile or page. Its contents are laid out the first time it is on screen.
struct Block {
    Box area = {};
    int index = -1;
    std::function<void(Block &)> build;
    bool built = false;
    std::vector<Piece> pieces;
    std::vector<Spot> spots;
};
struct Pane {
    Box frame = {};
    std::vector<Block> blocks;
    float height = 0, scroll = 0;

    float limit() const { return std::max(0.0f, height - (frame.bottom - frame.top)); }
    void clear() { blocks.clear(); height = scroll = 0; }
};

static HWND window, tips;
static ComPtr<ID2D1HwndRenderTarget> target;
static unsigned generation = 1;
static ID2D1RenderTarget *painting;
static Json view;
static std::string viewData, emojiData;
static ViewKind kind;
static Pane results, detail, side;
static int selected, hovered = -1, requested = -1, dragging;
static bool fresh = true, moving, tracking, light, waits, capturedDouble;
static float slide;
static ULONGLONG slideStart;
static std::wstring tip, shownPage;
static std::vector<std::pair<std::wstring, std::wstring>> emoji;
static Rgba emojiTint;

static Rgba ink(float alpha) { return colorOf(panel_look().ink, alpha); }
static Rgba subdued() { return colorOf(panel_look().muted); }
static Rgba linkColor() { return light ? colorOf(RGB(0, 95, 184)) : colorOf(RGB(110, 178, 255)); }
static float scale() { return panel_look().dpi / 96.0f; }

const Json &canvas_view() { return view; }
const Json &canvas_actions() {
    const Json &item = view[L"items"].at(selected);
    return item ? item[L"actions"] : view[L"actions"];
}
ViewKind canvas_kind(void) { return kind; }
HWND canvas_window(void) { return window; }

void openLink(const std::wstring &link) {
    for (const wchar_t *scheme : {L"https://", L"http://", L"mailto:"})
        if (!_wcsnicmp(link.c_str(), scheme, wcslen(scheme))) { ShellExecuteW(nullptr, nullptr, link.c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
}

// Building blocks

static void addFill(Block &block, Box area, Rgba color, float radius) {
    Piece piece{Piece::Fill, area, color};
    piece.radius = radius;
    block.pieces.push_back(piece);
}
static void addStroke(Block &block, Box area, Rgba color, float radius) {
    Piece piece{Piece::Stroke, area, color};
    piece.radius = radius;
    block.pieces.push_back(piece);
}
static void addPicture(Block &block, const Source &source, Box area, Rgba plain, bool cover = false) {
    if (!source) return;
    Piece piece{Piece::Picture, area, plain};
    piece.source = source;
    piece.cover = cover;
    block.pieces.push_back(piece);
}
static void addLayout(Block &block, ComPtr<IDWriteTextLayout> layout, float x, float y, Rgba color) {
    if (!layout) return;
    Piece piece{Piece::Text, box(x, y, 0, 0), color};
    piece.text = layout;
    block.pieces.push_back(piece);
}
// One line, cut off at `room`. Returns its width.
static float addText(Block &block, const std::wstring &text, float x, float y, float room, float size, int weight, Rgba color) {
    if (text.empty() || room <= 0) return 0;
    auto layout = textLayout(text, size, weight, room);
    float width = std::min(room, textWidth(layout.Get()));
    addLayout(block, layout, x, y, color);
    return width;
}
static float measured(const std::wstring &text, float size, int weight) {
    return text.empty() ? 0 : textWidth(textLayout(text, size, weight, 10000).Get());
}

struct Chip {
    std::wstring text;
    Source image;
    Rgba color;
    bool colored;
    float width;
};
static Chip chipFrom(const Json &entry, float room) {
    Chip chip;
    chip.text = entry[L"text"].text;
    chip.image = sourceFrom(entry[L"image"]);
    chip.colored = colorFrom(entry[L"color"], &chip.color);
    chip.width = std::min(room, (chip.image ? 24 : 7) + std::min(200.0f, measured(chip.text, 12, 500)) + 7);
    return chip;
}
static void addChip(Block &block, const Chip &chip, float x, float y) {
    Rgba base = chip.colored ? chip.color : ink(1), text = chip.colored ? chip.color : subdued();
    base.a = chip.colored ? 0.16f : 0.08f;
    addFill(block, box(x, y, chip.width, 20), base, 6);
    if (chip.image) addPicture(block, chip.image, box(x + 6, y + 3, 14, 14), text);
    float left = chip.image ? 24.0f : 7.0f;
    addText(block, chip.text, x + left, y + 2, chip.width - left - 5, 12, 500, text);
}

static float addAccessories(Block &block, const Json &accessories, float right, float floor) {
    for (size_t i = accessories.size(); i--;) {
        const Json &entry = accessories.at(i);
        const std::wstring &text = entry[L"text"].text;
        float width, start = right;
        if (entry[L"tag"]) {
            Chip chip = chipFrom(entry, 214);
            width = chip.width;
            if (right - width < floor) break;
            addChip(block, chip, right - width, 10);
        } else {
            Source image = sourceFrom(entry[L"image"]);
            Rgba color = subdued();
            colorFrom(entry[L"color"], &color);
            float left = image ? (text.empty() ? 16.0f : 20.0f) : 0, room = std::min(220.0f, measured(text, 12, 400));
            width = left + room;
            if (right - width < floor) break;
            if (image) addPicture(block, image, box(right - width, 12, 16, 16), subdued());
            addText(block, text, right - room, 11, room + 1, 12, 400, color);
        }
        if (entry[L"tooltip"]) block.spots.push_back({box(start - width, 8, width, 24), L"", entry[L"tooltip"].text});
        right -= width + 10;
    }
    return right;
}

// Lists

static void buildRow(Block &block) {
    const Json &item = view[L"items"].at(block.index);
    float width = block.area.right - block.area.left, left = 17;
    Source image = sourceFrom(item[L"image"]);
    if (image) {
        addPicture(block, image, box(18, 9, 22, 22), ink(1));
        left = 51;
    }
    const std::wstring &title = item[L"title"].text, &subtitle = item[L"subtitle"].text;
    float wanted = measured(title, 13, 500);
    float right = addAccessories(block, item[L"accessories"], width - 19, left + std::min(wanted, width * 0.45f) + 12);
    float shown = std::max(0.0f, std::min(wanted, right - left));
    addText(block, title, left, 11, shown + 1, 13, 500, ink(1));
    if (item[L"tooltip"]) block.spots.push_back({box(left, 6, shown, 28), L"", item[L"tooltip"].text});
    float at = left + shown + 9;
    if (right - at > 24) addText(block, subtitle, at, 12, right - at, 12, 400, subdued());
}

static float addHeader(Pane &pane, float top, float width, const Json &section) {
    if (!section[L"title"]) return top;
    Block block;
    block.area = box(0, top, width, 27);
    std::wstring title = section[L"title"].text, note = section[L"subtitle"].text;
    block.build = [=](Block &made) {
        float shown = addText(made, title, 17, 5, width - 34, 12, 400, subdued());
        addText(made, note, 17 + shown + 8, 5, width - 42 - shown, 12, 400, ink(0.42f));
    };
    pane.blocks.push_back(std::move(block));
    return top + 27;
}

static void layoutList(float width) {
    const Json &items = view[L"items"];
    float top = 4;
    double section = -1;
    for (size_t i = 0; i < items.size(); i++) {
        if (items.at(i)[L"section"].number != section) {
            section = items.at(i)[L"section"].number;
            top = addHeader(results, top, width, view[L"sections"].at((size_t)section));
        }
        Block block;
        block.area = box(0, top, width, 40);
        block.index = (int)i;
        block.build = buildRow;
        results.blocks.push_back(std::move(block));
        top += 40;
    }
    results.height = top + 6;
}

// Grids

static const Json &styled(const Json &section, const wchar_t *name) {
    const Json &own = section[name];
    return own ? own : view[L"tile"][name];
}

static void layoutGrid() {
    const Json &items = view[L"items"];
    float top = 4;
    for (size_t s = 0, i = 0; s < view[L"sections"].size(); s++) {
        const Json &section = view[L"sections"].at(s);
        top = addHeader(results, top, Width, section);
        int columns = std::max(1, (int)styled(section, L"columns").number);
        double aspect = styled(section, L"aspect").number > 0 ? styled(section, L"aspect").number : 1;
        float width = floorf((Width - 34 - 10 * (columns - 1)) / columns), tall = roundf((float)(width / aspect));
        const Json &margin = styled(section, L"inset");
        float share = margin.is(L"sm") ? 0.08f : margin.is(L"md") ? 0.16f : margin.is(L"lg") ? 0.24f : 0;
        float inset = roundf(std::min(width, tall) * share);
        bool cover = styled(section, L"fit").is(L"fill"), named = false, noted = false;
        size_t end = i;
        for (; end < items.size() && (size_t)items.at(end)[L"section"].number == s; end++) {
            named |= !items.at(end)[L"title"].text.empty();
            noted |= !items.at(end)[L"subtitle"].text.empty();
        }
        float full = tall + (named ? 22 : 0) + (noted ? 16 : 0);
        for (int at = 0; i < end; i++, at++) {
            Block block;
            block.area = box(17 + (at % columns) * (width + 10), top + 4 + (at / columns) * (full + 12), width, full);
            block.index = (int)i;
            block.build = [=](Block &made) {
                const Json &item = view[L"items"].at(made.index);
                addFill(made, box(0, 0, width, tall), ink(0.06f), 10);
                Source image = sourceFrom(item[L"image"]);
                Box area = {inset, inset, width - inset, tall - inset};
                if (image.kind == Source::Symbol || image.kind == Source::Text) {
                    float part = std::min(area.right - area.left, area.bottom - area.top) * 0.6f;
                    area = box((width - part) / 2, (tall - part) / 2, part, part);
                }
                addPicture(made, image, area, ink(1), cover);
                const std::wstring &title = item[L"title"].text;
                addText(made, title, 2, tall + 5, width - 4, 12, 500, ink(1));
                addText(made, item[L"subtitle"].text, 2, tall + (title.empty() ? 5 : 21), width - 4, 11, 400, subdued());
                if (item[L"tooltip"]) made.spots.push_back({box(0, 0, width, tall), L"", item[L"tooltip"].text});
                addStroke(made, box(1, 1, width - 2, tall - 2), ink(1), 9);
            };
            results.blocks.push_back(std::move(block));
            if (at % columns == columns - 1 || i == end - 1) results.height = top + 4 + (at / columns + 1) * (full + 12);
        }
        top = std::max(top, results.height);
    }
}

// Emoji

static bool textual(const std::wstring &section) {
    for (const wchar_t *name : {L"Arrows", L"Currency", L"Math", L"Punctuation", L"Keys"}) if (section == name) return true;
    return false;
}

static void layoutEmoji() {
    float side = floorf((Width - 2 * CellInset - (CellsPerRow - 1) * CellGap) / CellsPerRow), top = 0;
    for (size_t i = 0; i < emoji.size();) {
        size_t end = i;
        std::wstring section = emoji[i].first;
        while (end < emoji.size() && emoji[end].first == section) end++;
        Block header;
        std::wstring count = std::to_wstring(end - i);
        header.area = box(0, top, Width, CellHeader);
        header.build = [=](Block &made) {
            float shown = addText(made, section, CellInset, 14, 400, 12, 500, subdued());
            addText(made, count, CellInset + shown + 10, 14, 100, 12, 400, ink(0.42f));
        };
        results.blocks.push_back(std::move(header));
        top += CellHeader;
        float size = textual(section) ? 28.0f : 34.0f;
        for (size_t at = 0; i < end; i++, at++) {
            Block block;
            block.area = box(CellInset + (at % CellsPerRow) * (side + CellGap), top + (at / CellsPerRow) * (side + CellGap), side, side);
            block.index = (int)i;
            block.build = [=](Block &made) {
                auto layout = textLayout(emoji[made.index].second, size, 400, 1000, 1000);
                addLayout(made, layout, (side - textWidth(layout.Get())) / 2, (side - textHeight(layout.Get())) / 2, ink(1));
            };
            results.blocks.push_back(std::move(block));
            if (i == end - 1) top += (at / CellsPerRow + 1) * (side + CellGap);
        }
    }
    results.height = top + 6;
}

// The selected tile takes on the colour of its emoji.
static void tintEmoji() {
    emojiTint = ink(1);
    if (selected < 0 || selected >= (int)emoji.size()) return;
    Source source;
    source.kind = Source::Text;
    source.value = emoji[selected].second;
    std::vector<BYTE> pixels;
    if (!rasterize(source, 24, {0.5f, 0.5f, 0.5f, 1}, &pixels)) return;
    float sum[3] = {}, total = 0;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const BYTE *p = &pixels[i];
        float weight = (std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]})) / 255.0f + 0.02f * p[3] / 255;
        for (int c = 0; c < 3; c++) sum[c] += weight * p[c] / std::max<int>(1, p[3]);
        total += weight;
    }
    if (total > 0.01f) emojiTint = {std::min(1.0f, sum[2] / total), std::min(1.0f, sum[1] / total), std::min(1.0f, sum[0] / total), 1};
}

// Markdown

class InlinePicture final : public IDWriteInlineObject {
    LONG count = 1;
    Source source;
    float width, height;

public:
    InlinePicture(const Source &source, float width, float height) : source(source), width(width), height(height) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id != __uuidof(IUnknown) && id != __uuidof(IDWriteInlineObject)) { *out = nullptr; return E_NOINTERFACE; }
        *out = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&count); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG left = InterlockedDecrement(&count);
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown *) noexcept override {
        if (painting && drawSource(painting, source, box(x, y, width, height), ink(1), scale())) moving = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *out) noexcept override { *out = {width, height, height, FALSE}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *out) noexcept override { *out = {}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) noexcept override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }
};

struct Style { bool bold = false, italic = false, strike = false, mono = false; std::wstring link; };
struct Span { UINT32 from, to; Style style; };
struct Line {
    std::wstring text;
    std::vector<Span> spans;
    std::vector<std::pair<UINT32, Source>> pictures;
};

class Page {
    Block &block;
    float left, width;
    Rgba color = ink(1);
    int weight = 400;
    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING;

    static bool isBlock(const std::wstring &type) {
        for (const wchar_t *name : {L"p", L"ul", L"ol", L"li", L"pre", L"blockquote", L"hr", L"table", L"h1", L"h2", L"h3", L"h4", L"h5", L"h6", L"div"})
            if (type == name) return true;
        return false;
    }
    void inlineNode(const Json &node, Line &line, Style style) {
        if (node.kind == Json::String) {
            UINT32 from = (UINT32)line.text.size();
            line.text += node.text;
            line.spans.push_back({from, (UINT32)line.text.size(), style});
            return;
        }
        if (node.kind != Json::Array || node.size() < 2) return;
        const std::wstring &type = node.at(0).text;
        if (type == L"br") { line.text += L'\n'; return; }
        if (type == L"img") {
            line.pictures.push_back({(UINT32)line.text.size(), sourceFrom(node.at(1))});
            line.text += L'\xFFFC';
            return;
        }
        if (type == L"strong") style.bold = true;
        if (type == L"em") style.italic = true;
        if (type == L"del") style.strike = true;
        if (type == L"code") style.mono = true;
        if (type == L"a") style.link = node.at(1)[L"href"].text;
        for (size_t i = 2; i < node.size(); i++) inlineNode(node.at(i), line, style);
    }
    void flush(Line &line, float size, float after) {
        while (!line.text.empty() && (line.text.back() == L'\n' || line.text.back() == L' ')) line.text.pop_back();
        if (!line.text.empty()) {
            auto layout = textLayout(line.text, size, weight, width, 100000, true);
            place(layout, line, size);
            y += textHeight(layout.Get()) + after;
        }
        line = Line();
    }
    void place(ComPtr<IDWriteTextLayout> layout, const Line &line, float size) {
        if (!layout) return;
        UINT32 end = (UINT32)line.text.size();
        layout->SetTextAlignment(align);
        layout->SetLineSpacing(line.pictures.empty() ? DWRITE_LINE_SPACING_METHOD_UNIFORM : DWRITE_LINE_SPACING_METHOD_DEFAULT, size * 1.5f, size * 1.15f);
        Piece piece{Piece::Text, box(left, y, 0, 0), color};
        for (auto &span : line.spans) {
            if (span.from >= end) continue;
            DWRITE_TEXT_RANGE range = {span.from, std::min(span.to, end) - span.from};
            if (span.style.bold) layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, range);
            if (span.style.italic) layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
            if (span.style.strike) layout->SetStrikethrough(TRUE, range);
            if (span.style.mono) { layout->SetFontFamilyName(L"Consolas", range); layout->SetFontSize(size - 0.5f, range); }
            if (!span.style.link.empty()) piece.tints.push_back({range, linkColor()});
        }
        for (auto &picture : line.pictures) {
            if (picture.first >= end) continue;
            const Source &source = picture.second;
            bool pending = false;
            auto found = findPicture(source, (int)(width * scale()), &pending);
            if (!found && !pending && source.fallback) found = findPicture(*source.fallback, (int)(width * scale()), &pending);
            waits |= pending;
            float w = found ? found->width : source.kind == Source::Symbol ? size * 1.3f : 1, h = found ? found->height : w;
            if (source.width && source.height) { w = source.width; h = source.height; }
            else if (source.width) { h *= source.width / w; w = source.width; }
            else if (source.height) { w *= source.height / h; h = source.height; }
            if (w > width) { h *= width / w; w = width; }
            ComPtr<InlinePicture> object;
            object.Attach(new InlinePicture(source, w, h));
            layout->SetInlineObject(object.Get(), {picture.first, 1});
        }
        for (auto &span : line.spans) {
            if (span.from >= end || (!span.style.mono && span.style.link.empty())) continue;
            DWRITE_HIT_TEST_METRICS areas[32];
            UINT32 count = 0;
            if (FAILED(layout->HitTestTextRange(span.from, std::min(span.to, end) - span.from, left, y, areas, ARRAYSIZE(areas), &count))) continue;
            for (UINT32 i = 0; i < count; i++) {
                Box area = box(areas[i].left, areas[i].top, areas[i].width, areas[i].height);
                if (!span.style.link.empty()) block.spots.push_back({area, span.style.link, span.style.link});
                if (span.style.mono) addFill(block, {area.left - 2, area.top + 2, area.right + 2, area.bottom - 1}, ink(0.09f), 4);
            }
        }
        piece.text = layout;
        block.pieces.push_back(piece);
    }
    void list(const Json &node) {
        bool ordered = node.at(0).is(L"ol");
        int number = node.at(1)[L"start"] ? (int)node.at(1)[L"start"].number : 1;
        for (size_t i = 2; i < node.size(); i++) {
            const Json &item = node.at(i);
            if (item.kind != Json::Array) continue;
            const Json &checked = item.at(1)[L"checked"];
            std::wstring mark = checked.kind == Json::Bool ? (checked ? L"☑" : L"☐") : ordered ? std::to_wstring(number++) + L"." : L"•";
            auto layout = textLayout(mark, 13, 400, 40);
            if (layout) layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 13 * 1.5f, 13 * 1.15f);
            addLayout(block, layout, left, y, subdued());
            float start = y;
            left += 22;
            width -= 22;
            children(item, 4);
            left -= 22;
            width += 22;
            if (y == start) y += 22;
        }
        y += 5;
    }
    void table(const Json &node) {
        std::vector<const Json *> rows;
        for (size_t i = 2; i < node.size(); i++)
            for (size_t j = 2; j < node.at(i).size(); j++) if (node.at(i).at(j).kind == Json::Array) rows.push_back(&node.at(i).at(j));
        if (rows.empty()) return;
        size_t columns = std::max<size_t>(1, rows[0]->size() - 2);
        float cell = width / columns, start = left, room = width, top = y;
        for (const Json *row : rows) {
            float tall = 0, from = y;
            for (size_t c = 0; c < columns; c++) {
                const Json &content = row->at(c + 2);
                const Json &side = content.at(1)[L"align"];
                Line line;
                for (size_t i = 2; i < content.size(); i++) inlineNode(content.at(i), line, Style());
                left = start + c * cell + 7;
                width = cell - 14;
                y = from + 5;
                align = side.is(L"center") ? DWRITE_TEXT_ALIGNMENT_CENTER : side.is(L"right") ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
                weight = content.at(0).is(L"th") ? 600 : 400;
                flush(line, 13, 5);
                tall = std::max(tall, y - from);
            }
            y = from + std::max(tall, 26.0f);
            addFill(block, box(start, y, room, 1), ink(0.14f), 0);
        }
        addFill(block, box(start, top, room, 1), ink(0.14f), 0);
        for (size_t c = 0; c <= columns; c++) addFill(block, box(start + std::min(c * cell, room - 1), top, 1, y - top + 1), ink(0.14f), 0);
        left = start;
        width = room;
        weight = 400;
        align = DWRITE_TEXT_ALIGNMENT_LEADING;
        y += 12;
    }
    static void plain(const Json &node, std::wstring &out) {
        if (node.kind == Json::String) out += node.text;
        for (size_t i = 2; i < node.size(); i++) plain(node.at(i), out);
    }
    void blockNode(const Json &node, float after) {
        const std::wstring &type = node.at(0).text;
        if (type == L"ul" || type == L"ol") list(node);
        else if (type == L"table") table(node);
        else if (type == L"hr") {
            addFill(block, box(left, y + 6, width, 1), ink(0.16f), 0);
            y += 18;
        } else if (type == L"pre") {
            std::wstring code;
            plain(node, code);
            while (!code.empty() && code.back() == L'\n') code.pop_back();
            auto layout = textLayout(code, 12, 400, width - 20, 100000, true, L"Consolas");
            float tall = textHeight(layout.Get());
            addFill(block, box(left, y, width, tall + 16), ink(0.06f), 8);
            addLayout(block, layout, left + 10, y + 8, ink(1));
            y += tall + 26;
        } else if (type == L"blockquote") {
            float start = y;
            Rgba outer = color;
            color = subdued();
            left += 14;
            width -= 14;
            children(node, 9);
            left -= 14;
            width += 14;
            color = outer;
            addFill(block, box(left, start, 3, std::max(4.0f, y - start - 9)), ink(0.16f), 1.5f);
        } else if (type.size() == 2 && type[0] == L'h') {
            const float sizes[] = {21, 17, 15, 13, 13, 13};
            Line line;
            if (y > 14) y += 8;
            for (size_t i = 2; i < node.size(); i++) inlineNode(node.at(i), line, Style());
            weight = 600;
            flush(line, sizes[std::min(5, std::max(0, type[1] - L'1'))], 7);
            weight = 400;
        } else children(node, after);
    }

public:
    float y;

    Page(Block &block, float left, float y, float width) : block(block), left(left), width(width), y(y) {}
    void children(const Json &node, float after, size_t from = 2) {
        Line line;
        for (size_t i = from; i < node.size(); i++) {
            const Json &child = node.at(i);
            if (child.kind == Json::Array && isBlock(child.at(0).text)) {
                flush(line, 13, after);
                blockNode(child, after);
            } else inlineNode(child, line, Style());
        }
        flush(line, 13, after);
    }
};

// Metadata

static float addWrapped(Block &block, const std::wstring &text, float x, float y, float width, Rgba color, bool trailing, float *shown) {
    auto layout = textLayout(text, 12.5f, 400, width, 104, true);
    if (!layout) return 0;
    DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    layout->SetTrimming(&trimming, nullptr);
    if (trailing) layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    addLayout(block, layout, x, y, color);
    *shown = std::min(width, textWidth(layout.Get()));
    return std::min(104.0f, std::max(18.0f, textHeight(layout.Get())));
}

static float addMetadata(Block &block, const Json &entries, float x, float y, float width, bool stacked) {
    for (auto &entry : entries.items) {
        const Json &type = entry[L"type"];
        if (type.is(L"separator")) {
            addFill(block, box(x, y + 5, width, 1), ink(0.12f), 0);
            y += 14;
            continue;
        }
        float name = stacked ? width : std::min(width * 0.45f, measured(entry[L"title"].text, 12, 400));
        addText(block, entry[L"title"].text, x, y, name + 1, 12, 400, subdued());
        float room = stacked ? width : width - name - 16, top = stacked ? y + 18 : y - 1, bottom = top + 18;
        if (type.is(L"tags")) {
            std::vector<std::vector<Chip>> lines(1);
            float used = 0;
            for (auto &tag : entry[L"tags"].items) {
                Chip chip = chipFrom(tag, room);
                if (used && used + chip.width > room) { lines.emplace_back(); used = 0; }
                used += chip.width + 5;
                lines.back().push_back(chip);
            }
            for (auto &line : lines) {
                float total = -5;
                for (auto &chip : line) total += chip.width + 5;
                float at = stacked ? x : x + width - total;
                for (auto &chip : line) { addChip(block, chip, at, top); at += chip.width + 5; }
                bottom = top + 20;
                top += 25;
            }
        } else if (type.is(L"link")) {
            std::wstring text = entry[L"text"].text + L" ↗";
            float shown = std::min(room, measured(text, 12.5f, 400)), at = stacked ? x : x + width - shown;
            addText(block, text, at, top, room, 12.5f, 400, linkColor());
            block.spots.push_back({box(at, top, shown, 18), entry[L"target"].text, entry[L"target"].text});
        } else {
            Source image = sourceFrom(entry[L"image"]);
            Rgba color = ink(1);
            colorFrom(entry[L"color"], &color);
            float left = image ? 21.0f : 0, shown = 0;
            const std::wstring &text = entry[L"text"].text;
            if (!text.empty()) bottom = top + addWrapped(block, text, stacked ? x + left : x + width - room + left, top, room - left, color, !stacked, &shown);
            else if (image) shown = -5;
            if (image) addPicture(block, image, box(stacked ? x : x + width - shown - left, top + 1, 16, 16), subdued());
        }
        y = bottom + (stacked ? 12 : 9);
    }
    return y;
}

static void layoutDetail(bool split) {
    const Json &page = view[L"detail"];
    std::wstring key = page[L"page"].text;
    float at = !key.empty() && key == shownPage ? detail.scroll : 0;
    shownPage = key;
    waits = false;
    detail.clear();
    side.clear();
    const Json &metadata = page[L"metadata"];
    bool beside = !split && metadata.size();
    float from = split ? SplitWidth : 0, width = Width - from - (beside ? SideWidth : 0);
    detail.frame = {from, 0, from + width, Height};
    Block block;
    Page flow(block, Inset + 2, 14, width - 2 * Inset - 4);
    flow.children(page[L"markdown"], 9, 0);
    float bottom = flow.y;
    if (!beside && metadata.size()) bottom = addMetadata(block, metadata, Inset + 2, bottom + 5, width - 2 * Inset - 4, false);
    block.area = box(0, 0, width, bottom + 8);
    block.built = true;
    detail.height = bottom + 8;
    detail.blocks.push_back(std::move(block));
    detail.scroll = std::min(at, detail.limit());
    if (!beside) return;
    side.frame = {width, 0, Width, Height};
    Block facts;
    float end = addMetadata(facts, metadata, Inset, 14, SideWidth - 2 * Inset, true);
    facts.area = box(0, 0, SideWidth, end);
    facts.built = true;
    side.height = end;
    side.blocks.push_back(std::move(facts));
}

static void layoutEmpty() {
    const Json &empty = view[L"empty"];
    Block block;
    block.area = box(0, 0, Width, Height);
    Source image = sourceFrom(empty[L"image"]);
    float y = Height / 2 - 14;
    addPicture(block, image, box(Width / 2 - 26, y - 66, 52, 52), subdued());
    auto title = textLayout(empty[L"title"].text, 15, 500, Width - 80);
    addLayout(block, title, (Width - textWidth(title.Get())) / 2, y, ink(1));
    auto text = textLayout(empty[L"text"].text, 13, 400, 400, 80, true);
    if (text) text->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    addLayout(block, text, Width / 2 - 200, y + 26, subdued());
    block.built = true;
    results.height = Height;
    results.blocks.push_back(std::move(block));
}

// Showing and moving

static void redraw() { if (window) InvalidateRect(window, nullptr, FALSE); }

static Block *blockAt(int index) {
    for (auto &block : results.blocks) if (block.index == index) return &block;
    return nullptr;
}

static void reveal() {
    Block *block = blockAt(selected);
    if (!block) return;
    float page = results.frame.bottom - results.frame.top, top = block->area.top - 4, bottom = block->area.bottom + 8;
    // The first row brings its heading along.
    bool first = true;
    for (auto &other : results.blocks) if (other.index >= 0 && other.area.top < block->area.top) { first = false; break; }
    if (first) top = 0;
    if (top < results.scroll) results.scroll = top;
    if (bottom > results.scroll + page) results.scroll = bottom - page;
    results.scroll = std::max(0.0f, std::min(results.scroll, results.limit()));
}

static void askMore() {
    int count = (int)view[L"items"].size();
    if (!view[L"more"] || requested == count || results.scroll < results.limit() - 200) return;
    requested = count;
    panel_emit(48);
}

// Tells screen readers what is selected, because the page is drawn as one surface.
static void announce() {
    std::wstring text;
    if (kind == ViewEmoji) text = selected >= 0 && selected < (int)emoji.size() ? emoji[selected].second : L"";
    else {
        const Json &item = view[L"items"].at(selected);
        text = item[L"title"].text;
        if (item[L"subtitle"]) text += L", " + item[L"subtitle"].text;
    }
    SetWindowTextW(window, text.c_str());
    if (text.empty() || !UiaClientsAreListening()) return;
    ComPtr<IRawElementProviderSimple> provider;
    if (FAILED(UiaHostProviderFromHwnd(window, &provider))) return;
    BSTR name = SysAllocString(text.c_str()), id = SysAllocString(L"selection");
    UiaRaiseNotificationEvent(provider.Get(), NotificationKind_ItemAdded, NotificationProcessing_MostRecent, name, id);
    SysFreeString(name);
    SysFreeString(id);
}

void canvas_select(uint32_t index) {
    if (kind == ViewNone || selected == (int)index) return;
    selected = (int)index;
    if (kind == ViewEmoji) tintEmoji();
    reveal();
    announce();
    redraw();
}

static void layout() {
    float at = results.scroll;
    results.clear();
    results.frame = {0, 0, Width, Height};
    detail.frame = side.frame = {};
    hovered = -1;
    bool filled = view[L"items"].size() > 0, split = kind == ViewList && filled && view[L"split"];
    if (kind == ViewEmoji) layoutEmoji();
    else if (kind == ViewDetail) layoutDetail(false);
    else if ((kind == ViewList || kind == ViewGrid) && !filled) { if (!view[L"loading"]) layoutEmpty(); }
    else if (kind == ViewList) {
        if (split) results.frame.right = SplitWidth;
        layoutList(results.frame.right);
        if (split) layoutDetail(true);
    } else if (kind == ViewGrid) layoutGrid();
    results.scroll = std::min(at, results.limit());
}

ViewKind canvas_show(uint32_t mode, uint32_t index, BOOL waiting) {
    ViewKind before = kind;
    const Json &type = view[L"kind"];
    kind = waiting ? ViewNone : mode == 4 ? ViewEmoji : type.is(L"list") ? ViewList : type.is(L"grid") ? ViewGrid :
           type.is(L"detail") ? ViewDetail : type.is(L"form") ? ViewForm : ViewNone;
    bool themed = light != !!panel_look().light;
    light = !!panel_look().light;
    if (kind == ViewForm) form_show(view[L"fields"], themed);
    else form_hide();
    bool visible = kind != ViewNone && kind != ViewForm;
    if (visible) {
        bool moved = before != kind || selected != (int)index;
        selected = (int)index;
        if (before != kind) { results.scroll = 0; shownPage.clear(); }
        if (fresh || themed || before != kind) layout();
        if (kind == ViewEmoji && (moved || themed || fresh)) tintEmoji();
        if (moved || fresh) { reveal(); announce(); }
        fresh = false;
        askMore();
    } else if (before != ViewNone) { results.clear(); detail.clear(); side.clear(); fresh = true; }
    panel_frost(window);
    ShowWindow(window, visible ? SW_SHOWNA : SW_HIDE);
    if (visible && before != kind) {
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        if (animate) { slide = 14; slideStart = GetTickCount64(); }
    }
    // A page that still loads shows a moving line at the top.
    if ((visible || kind == ViewForm) && view[L"loading"]) SetTimer(window, 1, 33, nullptr);
    redraw();
    return kind;
}

extern "C" void bc_view(const uint8_t *data, size_t len) {
    if (viewData.size() == len && !memcmp(viewData.data(), data, len)) return;
    size_t before = view[L"items"].size();
    viewData.assign((const char *)data, len);
    view = len ? JsonReader(data, len).read() : Json();
    if (view[L"items"].size() != before) requested = -1;
    fresh = true;
}

extern "C" void bc_detail(const uint8_t *data, size_t len) {
    Json next = JsonReader(data, len).read();
    if (next.kind != Json::Object || !view[L"split"]) return;
    bool found = false;
    for (auto &field : view.fields) if (field.first == L"detail") { field.second = next; found = true; }
    if (!found) view.fields.emplace_back(L"detail", next);
    viewData.clear();
    if (kind == ViewList && view[L"items"].size()) { layoutDetail(true); redraw(); }
}

extern "C" void bc_grid(const uint8_t *data, size_t len) {
    if (emojiData.size() == len && !memcmp(emojiData.data(), data, len)) return;
    emojiData.assign((const char *)data, len);
    emoji.clear();
    std::wstring text = widen(emojiData.data(), len);
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find(L'\n', at), tab = text.find(L'\t', at);
        if (end == std::wstring::npos) end = text.size();
        if (tab != std::wstring::npos && tab + 1 < end) emoji.push_back({text.substr(at, tab - at), text.substr(tab + 1, end - tab - 1)});
        at = end + 1;
    }
    results.scroll = 0;
    fresh = true;
}

void canvas_tidy(void) {
    if (kind != ViewNone) return;
    emoji.clear();
    emojiData.clear();
    forgetPictures();
    target.Reset();
    generation++;
}

// Painting

static bool paintPane(Pane &pane, bool rows) {
    if (pane.frame.right <= pane.frame.left) return false;
    ComPtr<ID2D1SolidColorBrush> brush;
    target->CreateSolidColorBrush(ink(1), &brush);
    if (!brush) return false;
    target->PushAxisAlignedClip(pane.frame, D2D1_ANTIALIAS_MODE_ALIASED);
    float tall = pane.frame.bottom - pane.frame.top;
    for (auto &block : pane.blocks) {
        if (block.area.bottom < pane.scroll || block.area.top > pane.scroll + tall) continue;
        if (!block.built) { block.built = true; block.build(block); }
        float x = pane.frame.left + block.area.left, y = pane.frame.top + block.area.top - pane.scroll;
        float w = block.area.right - block.area.left, h = block.area.bottom - block.area.top;
        bool chosen = rows && block.index >= 0 && block.index == selected, under = rows && block.index >= 0 && block.index == hovered;
        if (kind == ViewList && (chosen || under)) {
            brush->SetColor(ink(chosen ? 0.10f : 0.05f));
            target->FillRoundedRectangle({box(x + 8, y, w - 16, h), 8, 8}, brush.Get());
        }
        if (kind == ViewEmoji && block.index >= 0) {
            Rgba fill = emojiTint;
            fill.a = 0.32f;
            brush->SetColor(chosen ? fill : ink(under ? 0.10f : 0.05f));
            target->FillRoundedRectangle({box(x, y, w, h), 12, 12}, brush.Get());
            if (chosen) {
                Rgba line = emojiTint, base = ink(1);
                line = {line.r * 0.4f + base.r * 0.6f, line.g * 0.4f + base.g * 0.6f, line.b * 0.4f + base.b * 0.6f, 1};
                brush->SetColor(line);
                target->DrawRoundedRectangle({box(x + 1, y + 1, w - 2, h - 2), 11, 11}, brush.Get(), 2);
            }
        }
        for (auto &piece : block.pieces) {
            Box area = {x + piece.area.left, y + piece.area.top, x + piece.area.right, y + piece.area.bottom};
            brush->SetColor(piece.color);
            if (piece.kind == Piece::Fill) target->FillRoundedRectangle({area, piece.radius, piece.radius}, brush.Get());
            else if (piece.kind == Piece::Stroke) {
                if (!chosen && !under) continue;
                brush->SetColor(ink(chosen ? 1 : 0.2f));
                target->DrawRoundedRectangle({area, piece.radius, piece.radius}, brush.Get(), 2);
            } else if (piece.kind == Piece::Picture) moving |= drawSource(target.Get(), piece.source, area, piece.color, scale(), piece.cover);
            else {
                if (piece.painted != generation) {
                    piece.painted = generation;
                    for (auto &tint : piece.tints) {
                        ComPtr<ID2D1SolidColorBrush> own;
                        if (SUCCEEDED(target->CreateSolidColorBrush(tint.second, &own))) piece.text->SetDrawingEffect(own.Get(), tint.first);
                    }
                }
                target->DrawTextLayout({area.left, area.top}, piece.text.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
        }
    }
    if (pane.limit() > 0) {
        float size = std::max(28.0f, tall * tall / pane.height), at = (tall - size) * pane.scroll / pane.limit();
        brush->SetColor(ink(0.22f));
        target->FillRoundedRectangle({box(pane.frame.right - 7, pane.frame.top + at, 4, size), 2, 2}, brush.Get());
    }
    target->PopAxisAlignedClip();
    return true;
}

static void paint() {
    RECT client;
    GetClientRect(window, &client);
    float dpi = (float)panel_look().dpi;
    if (!target) {
        auto options = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi);
        auto place = D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(client.right, client.bottom));
        if (!drawing() || FAILED(drawing()->CreateHwndRenderTarget(options, place, &target))) return;
        generation++;
    }
    moving = false;
    painting = target.Get();
    target->BeginDraw();
    target->Clear(colorOf(panel_look().bg));
    if (slide) {
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        int elapsed = (int)(GetTickCount64() - slideStart);
        if (!animate || elapsed >= 170) { slide = 0; KillTimer(window, 2); }
        else {
            int t = elapsed * 1000 / 170, u = 1000 - t;
            int curved = 1000 - (u * u / 1000) * u / 1000;
            slide = 14.0f * (1000 - curved) / 1000.0f;
            target->SetTransform(D2D1::Matrix3x2F::Translation(slide, 0));
            SetTimer(window, 2, 16, nullptr);
        }
    }
    paintPane(results, true);
    paintPane(detail, false);
    paintPane(side, false);
    ComPtr<ID2D1SolidColorBrush> brush;
    target->CreateSolidColorBrush(ink(0.12f), &brush);
    if (brush && detail.frame.left > 0) target->FillRectangle(box(detail.frame.left, 0, 1, Height), brush.Get());
    if (brush && side.frame.right > side.frame.left) target->FillRectangle(box(side.frame.left, 0, 1, Height), brush.Get());
    target->SetTransform(D2D1::Matrix3x2F::Identity());
    bool loading = !!view[L"loading"] && kind != ViewEmoji;
    if (loading) {
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        float at = animate ? (GetTickCount64() % 1300) / 1300.0f * (Width + 220) - 220 : 0;
        ComPtr<ID2D1GradientStopCollection> stops;
        ComPtr<ID2D1LinearGradientBrush> glow;
        D2D1_GRADIENT_STOP colors[] = {{0, ink(0)}, {0.5f, ink(0.55f)}, {1, ink(0)}};
        target->CreateGradientStopCollection(colors, 3, &stops);
        if (stops && SUCCEEDED(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({at, 0}, {at + 220, 0}), stops.Get(), &glow)))
            target->FillRectangle(box(at, 0, 220, 1.5f), glow.Get());
    }
    HRESULT result = target->EndDraw();
    painting = nullptr;
    if (result == D2DERR_RECREATE_TARGET) { target.Reset(); redraw(); }
    if (moving || loading) SetTimer(window, 1, 33, nullptr);
}

// Mouse and keys

static bool inside(Box area, float x, float y) { return x >= area.left && x < area.right && y >= area.top && y < area.bottom; }

static Pane *paneAt(float x, float y) {
    for (Pane *pane : {&results, &detail, &side}) if (inside(pane->frame, x, y) && pane->frame.right > pane->frame.left && !pane->blocks.empty()) return pane;
    return nullptr;
}

static Block *hit(Pane *pane, float x, float y, const Spot **spot) {
    *spot = nullptr;
    if (!pane) return nullptr;
    x -= pane->frame.left;
    y += pane->scroll - pane->frame.top;
    for (auto &block : pane->blocks) {
        if (!inside(block.area, x, y)) continue;
        for (auto &candidate : block.spots) if (inside(candidate.area, x - block.area.left, y - block.area.top)) *spot = &candidate;
        return &block;
    }
    return nullptr;
}

static void scrollPane(Pane &pane, float distance) {
    float next = std::max(0.0f, std::min(pane.limit(), pane.scroll + distance));
    if (next == pane.scroll) return;
    pane.scroll = next;
    if (&pane == &results) askMore();
    redraw();
}

BOOL canvas_scroll(WPARAM key) {
    if (kind != ViewDetail) return FALSE;
    float page = Height - 40;
    if (key == VK_DOWN) scrollPane(detail, 44);
    else if (key == VK_UP) scrollPane(detail, -44);
    else if (key == VK_NEXT || key == VK_SPACE) scrollPane(detail, key == VK_SPACE && GetKeyState(VK_SHIFT) < 0 ? -page : page);
    else if (key == VK_PRIOR) scrollPane(detail, -page);
    else if (key == VK_HOME) scrollPane(detail, -detail.height);
    else if (key == VK_END) scrollPane(detail, detail.height);
    else return FALSE;
    return TRUE;
}

BOOL canvas_wheel(const MSG *msg) {
    POINT point = {GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
    if (!IsWindowVisible(window) || WindowFromPoint(point) != window || msg->hwnd == window) return FALSE;
    SendMessageW(window, WM_MOUSEWHEEL, msg->wParam, msg->lParam);
    return TRUE;
}

static void pointAt(float x, float y) {
    const Spot *spot;
    Pane *pane = paneAt(x, y);
    Block *block = hit(pane, x, y, &spot);
    int index = pane == &results && block ? block->index : -1;
    std::wstring next = spot ? spot->tip : L"";
    if (next != tip) {
        tip = next;
        TOOLINFOW info = {sizeof info, 0, window};
        info.lpszText = &tip[0];
        SendMessageW(tips, TTM_UPDATETIPTEXTW, 0, (LPARAM)&info);
        if (tip.empty()) SendMessageW(tips, TTM_POP, 0, 0);
    }
    SetCursor(LoadCursorW(nullptr, spot && !spot->link.empty() ? IDC_HAND : IDC_ARROW));
    if (index != hovered) { hovered = index; redraw(); }
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    float x = GET_X_LPARAM(l) / scale(), y = GET_Y_LPARAM(l) / scale();
    const Spot *spot;
    switch (msg) {
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        if (target) target->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l)));
        return 0;
    case WM_TIMER:
        if (w != 2) KillTimer(hwnd, w);
        redraw();
        return 0;
    case WM_PICTURE:
        receivePicture(l);
        tray_refresh();
        // Its size is only known now, and text around it has to move.
        if (waits && (kind == ViewDetail || kind == ViewList)) layoutDetail(kind == ViewList);
        redraw();
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) return TRUE;
        break;
    case WM_MOUSEMOVE:
        if (dragging) {
            float tall = Height, size = std::max(28.0f, tall * tall / results.height);
            Pane &pane = dragging == 1 ? results : dragging == 2 ? detail : side;
            size = std::max(28.0f, tall * tall / pane.height);
            pane.scroll = std::max(0.0f, std::min(pane.limit(), (y - size / 2) / (tall - size) * pane.limit()));
            if (dragging == 1) askMore();
            redraw();
            return 0;
        }
        if (!tracking) {
            TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, hwnd, 0};
            tracking = TrackMouseEvent(&track) != 0;
        }
        pointAt(x, y);
        return 0;
    case WM_MOUSELEAVE:
        tracking = false;
        if (hovered >= 0) { hovered = -1; redraw(); }
        return 0;
    case WM_MOUSEWHEEL: {
        POINT point = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(hwnd, &point);
        Pane *pane = paneAt(point.x / scale(), point.y / scale());
        if (pane) scrollPane(*pane, -GET_WHEEL_DELTA_WPARAM(w) / 120.0f * 72);
        pointAt(point.x / scale(), point.y / scale());
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        Pane *pane = paneAt(x, y);
        if (pane && pane->limit() > 0 && x > pane->frame.right - 11) {
            dragging = pane == &results ? 1 : pane == &detail ? 2 : 3;
            SetCapture(hwnd);
            SendMessageW(hwnd, WM_MOUSEMOVE, w, l);
            return 0;
        }
        capturedDouble = msg == WM_LBUTTONDBLCLK;
        SetCapture(hwnd);
        return 0;
    }
    case WM_CAPTURECHANGED:
        dragging = 0;
        return 0;
    case WM_LBUTTONUP: {
        bool held = GetCapture() == hwnd, scrolled = dragging != 0;
        ReleaseCapture();
        if (!held || scrolled) return 0;
        Pane *pane = paneAt(x, y);
        Block *block = hit(pane, x, y, &spot);
        if (spot && !spot->link.empty()) openLink(spot->link);
        else if (pane == &results && block && block->index >= 0) {
            // A list runs what is clicked. Beside a preview or in a grid, the first click only selects.
            bool runs = capturedDouble || (kind == ViewList && !view[L"split"]);
            panel_emit(((uint32_t)block->index << 8) | (runs ? 12 : 14));
        }
        if (kind != ViewDetail) SetFocus(panel_look().query);
        return 0;
    }
    case WM_RBUTTONUP: {
        Pane *pane = paneAt(x, y);
        Block *block = hit(pane, x, y, &spot);
        if (pane == &results && block && block->index >= 0) panel_emit(((uint32_t)block->index << 8) | 15);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

// Shortcuts

static UINT modifiersOf(const Json &names) {
    UINT mods = 0;
    bool command = false, control = false;
    for (auto &name : names.items) {
        command |= name.is(L"cmd");
        control |= name.is(L"ctrl");
        if (name.is(L"opt") || name.is(L"alt")) mods |= MOD_ALT;
        if (name.is(L"shift")) mods |= MOD_SHIFT;
        if (name.is(L"windows")) mods |= MOD_WIN;
    }
    // Shortcuts written for a Mac use ⌘ where Windows has Ctrl. With both, Alt stands in for the second key.
    if (command || control) mods |= MOD_CONTROL;
    if (command && control) mods |= MOD_ALT;
    return mods;
}

static UINT keyOf(const std::wstring &name) {
    const struct { const wchar_t *name; UINT key; } names[] = {
        {L"return", VK_RETURN}, {L"enter", VK_RETURN}, {L"delete", VK_BACK}, {L"backspace", VK_BACK}, {L"deleteForward", VK_DELETE},
        {L"tab", VK_TAB}, {L"space", VK_SPACE}, {L"escape", VK_ESCAPE}, {L"arrowUp", VK_UP}, {L"arrowDown", VK_DOWN},
        {L"arrowLeft", VK_LEFT}, {L"arrowRight", VK_RIGHT}, {L"home", VK_HOME}, {L"end", VK_END}, {L"pageUp", VK_PRIOR}, {L"pageDown", VK_NEXT},
    };
    for (auto &entry : names) if (name == entry.name) return entry.key;
    if (name.size() != 1) return 0;
    SHORT code = VkKeyScanW(towlower(name[0]));
    return code == -1 ? 0 : LOBYTE(code);
}

std::wstring shortcutText(const Json &shortcut) {
    UINT mods = modifiersOf(shortcut[L"modifiers"]);
    std::wstring name = shortcut[L"key"].text, out;
    if (name.empty()) return out;
    if (mods & MOD_WIN) out += L"Win+";
    if (mods & MOD_CONTROL) out += L"Ctrl+";
    if (mods & MOD_ALT) out += L"Alt+";
    if (mods & MOD_SHIFT) out += L"Shift+";
    const struct { const wchar_t *name, *shown; } names[] = {
        {L"return", L"Enter"}, {L"enter", L"Enter"}, {L"delete", L"Backspace"}, {L"backspace", L"Backspace"}, {L"deleteForward", L"Del"},
        {L"tab", L"Tab"}, {L"space", L"Space"}, {L"escape", L"Esc"}, {L"arrowUp", L"↑"}, {L"arrowDown", L"↓"}, {L"arrowLeft", L"←"},
        {L"arrowRight", L"→"}, {L"home", L"Home"}, {L"end", L"End"}, {L"pageUp", L"PgUp"}, {L"pageDown", L"PgDn"},
    };
    for (auto &entry : names) if (name == entry.name) return out + entry.shown;
    for (wchar_t c : name) out += (wchar_t)towupper(c);
    return out;
}

BOOL canvas_shortcut(const MSG *msg) {
    if (kind == ViewNone || kind == ViewEmoji) return FALSE;
    UINT held = (GetKeyState(VK_CONTROL) < 0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU) < 0 ? MOD_ALT : 0) |
                (GetKeyState(VK_SHIFT) < 0 ? MOD_SHIFT : 0) | (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0 ? MOD_WIN : 0);
    UINT key = (UINT)msg->wParam;
    if (!(held & ~MOD_SHIFT)) return FALSE;
    // AltGr types characters on many keyboards, and reads as Ctrl and Alt.
    if ((held & MOD_ALT) && GetKeyState(VK_RMENU) < 0) return FALSE;
    if (held == MOD_CONTROL && (key == 'K' || key == 'W' || key == 'V' || key == 'A' || key == 'Z')) return FALSE;
    if (held == MOD_CONTROL && (key == 'C' || key == 'X')) {
        DWORD from = 0, to = 0;
        SendMessageW(GetFocus(), EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
        if (from != to) return FALSE;
    }
    const Json &actions = canvas_actions();
    for (size_t i = 0; i < actions.size(); i++) {
        const Json &shortcut = actions.at(i)[L"shortcut"];
        if (!shortcut || modifiersOf(shortcut[L"modifiers"]) != held || keyOf(shortcut[L"key"].text) != key) continue;
        panel_emit((uint32_t)(13 | (i << 8)));
        return TRUE;
    }
    return FALSE;
}

BOOL canvas_open(void) {
    Look look = panel_look();
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW type = {};
    type.style = CS_DBLCLKS;
    type.lpfnWndProc = proc;
    type.hInstance = instance;
    type.lpszClassName = L"BloodcastCanvas";
    RegisterClassW(&type);
    auto px = [&](int value) { return MulDiv(value, look.dpi, 96); };
    window = CreateWindowExW(0, type.lpszClassName, L"", WS_CHILD, 0, px(PanelHeader), px(PanelWidth), px(PanelBody), look.window, nullptr, instance, nullptr);
    panel_frost(window);
    tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, look.window, nullptr, instance, nullptr);
    if (!window) return FALSE;
    TOOLINFOW info = {sizeof info, TTF_IDISHWND | TTF_SUBCLASS, window};
    info.uId = (UINT_PTR)window;
    info.lpszText = &tip[0];
    // Pointing at another spot changes the text of this one tool.
    info.uFlags = TTF_SUBCLASS;
    info.uId = 0;
    GetClientRect(window, &info.rect);
    SendMessageW(tips, TTM_ADDTOOLW, 0, (LPARAM)&info);
    SendMessageW(tips, TTM_SETMAXTIPWIDTH, 0, px(420));
    return TRUE;
}

void canvas_close(void) {
    form_close();
    target.Reset();
    if (tips) DestroyWindow(tips);
    if (window) DestroyWindow(window);
    window = tips = nullptr;
    UnregisterClassW(L"BloodcastCanvas", GetModuleHandleW(nullptr));
}
