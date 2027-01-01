#include "ui/ListTable.h"

#include <FL/Fl.H>
#include <FL/Fl_Tooltip.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <utility>

namespace verdad {
namespace {

constexpr int kPad = 6;

} // namespace

ListTable::ListTable(int X, int Y, int W, int H)
    : Fl_Table(X, Y, W, H) {
    col_header(1);
    row_header(0);
    col_resize(1);
    row_resize(0);
    col_resize_min(30);
    tab_cell_nav(0);
    color(FL_BACKGROUND2_COLOR);
    selection_color(FL_SELECTION_COLOR);
    end();
}

void ListTable::setColumns(std::vector<Column> columns) {
    columns_ = std::move(columns);
    cols(static_cast<int>(columns_.size()));
    stretches_ = true;
    fontSize_ = 0;
    updateFont();
}

void ListTable::setHeadings(bool shown) {
    col_header(shown ? 1 : 0);
}

void ListTable::setRowCount(int count) {
    if (selected_ >= count) selected_ = -1;
    pressed_ = {};
    tipCell_ = {};
    if (count != rows()) {
        const int position = row_position();
        rows(count);
        row_height_all(labelsize() + 10);
        if (count > 0) row_position(std::min(position, count - 1));
        fitColumns();
    }
    redraw();
}

int ListTable::rowsInView() {
    int width = 0;
    int height = 0;
    int x = 0;
    int y = 0;
    get_bounds(CONTEXT_TABLE, x, y, width, height);
    return std::max(1, height / std::max(1, labelsize() + 10));
}

void ListTable::select(int row) {
    if (row < -1 || row >= rows()) row = -1;
    selected_ = row;
    if (row >= 0) {
        const int first = row_position();
        const int inView = rowsInView();
        if (row < first) {
            row_position(row);
        } else if (row >= first + inView) {
            row_position(row - inView + 1);
        }
    }
    redraw();
}

void ListTable::moveTo(int row) {
    if (rows() == 0) return;
    row = std::clamp(row, 0, rows() - 1);
    if (row == selected_) return;
    select(row);
    if (onSelect) onSelect(row);
}

void ListTable::setSort(int column, bool descending) {
    sortColumn_ = column;
    sortDescending_ = descending;
    redraw();
}

void ListTable::setEmptyText(const std::string& text) {
    if (emptyText_ == text) return;
    emptyText_ = text;
    if (rows() == 0) redraw();
}

void ListTable::updateFont() {
    if (fontSize_ == labelsize() && font_ == labelfont()) return;
    fontSize_ = labelsize();
    font_ = labelfont();
    row_height_all(labelsize() + 10);
    col_header_height(labelsize() + 12);
    for (int c = 0; c < cols(); ++c) {
        col_width(c, column(c).width * labelsize() / 14);
    }
    fitColumns();
}

void ListTable::fitColumns() {
    if (!stretches_ || columns_.empty()) return;
    int others = 0;
    int stretch = -1;
    for (int c = 0; c < cols(); ++c) {
        if (column(c).stretch) stretch = c;
        else others += col_width(c);
    }
    if (stretch < 0) return;

    int room = w() - Fl::box_dw(box());
    const int height = h() - Fl::box_dh(box()) - (col_header() ? col_header_height() : 0);
    if (rows() * (labelsize() + 10) > height) {
        room -= scrollbar_size() > 0 ? scrollbar_size() : Fl::scrollbar_size();
    }
    const int least = column(stretch).width * labelsize() / 14;
    col_width(stretch, std::max(least, room - others));
}

void ListTable::resize(int X, int Y, int W, int H) {
    Fl_Table::resize(X, Y, W, H);
    fitColumns();
}

void ListTable::draw() {
    // The fonts of a window are set after it was made.
    updateFont();
    Fl_Table::draw();
    if (rows() == 0 && !emptyText_.empty()) {
        const int top = col_header() ? col_header_height() : 0;
        const int X = x() + 2 * kPad;
        const int Y = y() + top + 2;
        const int W = w() - 4 * kPad;
        const int H = h() - top - 4;
        fl_push_clip(X, Y, W, H);
        fl_color(color());
        fl_rectf(X, Y, W, H);
        fl_color(fl_inactive(FL_FOREGROUND_COLOR));
        fl_font(labelfont(), labelsize());
        fl_draw(emptyText_.c_str(), X, Y, W, H, FL_ALIGN_CENTER | FL_ALIGN_WRAP);
        fl_pop_clip();
    }
}

void ListTable::draw_cell(TableContext context, int R, int C, int X, int Y, int W, int H) {
    if (context == CONTEXT_COL_HEADER) drawHeading(C, X, Y, W, H);
    else if (context == CONTEXT_CELL) drawBody(R, C, X, Y, W, H);
}

void ListTable::drawHeading(int C, int X, int Y, int W, int H) {
    fl_push_clip(X, Y, W, H);
    fl_draw_box(C == pressedHeading_ ? FL_THIN_DOWN_BOX : FL_THIN_UP_BOX, X, Y, W, H,
                col_header_color());
    if (column(C).kind == Column::Kind::Check && onCheckAll) {
        drawCheckBox(X, Y, W, H, rows() > 0 && areAllChecked && areAllChecked());
        fl_pop_clip();
        return;
    }
    int textW = W - 2 * kPad;
    if (C == sortColumn_) {
        const int size = labelsize() * 2 / 3;
        fl_draw_arrow(Fl_Rect(X + W - size - kPad, Y + (H - size) / 2, size, size),
                      FL_ARROW_SINGLE, sortDescending_ ? FL_ORIENT_DOWN : FL_ORIENT_UP,
                      FL_FOREGROUND_COLOR);
        textW -= size + 2;
    }
    fl_color(FL_FOREGROUND_COLOR);
    fl_font(labelfont(), labelsize());
    const Fl_Align align = column(C).kind == Column::Kind::Text ? column(C).align
                                                                : FL_ALIGN_CENTER;
    fl_draw(column(C).title.c_str(), X + kPad, Y, textW, H, align | FL_ALIGN_CLIP);
    fl_pop_clip();
}

void ListTable::drawCheckBox(int X, int Y, int W, int H, bool checked) {
    const int size = std::min(labelsize() + 2, H - 4);
    const int boxX = X + (W - size) / 2;
    const int boxY = Y + (H - size) / 2;
    fl_color(color());
    fl_rectf(boxX, boxY, size, size);
    fl_color(fl_color_average(FL_FOREGROUND_COLOR, color(), 0.55f));
    fl_rect(boxX, boxY, size, size);
    if (checked) {
        fl_draw_check(Fl_Rect(boxX + 1, boxY + 1, size - 2, size - 2), FL_FOREGROUND_COLOR);
    }
}

bool ListTable::buttonActive(int row, int column) const {
    return active_r() && (!isButtonActive || isButtonActive(row, column));
}

void ListTable::drawBody(int R, int C, int X, int Y, int W, int H) {
    const bool chosen = R == selected_;
    const Fl_Color back =
        chosen ? (Fl::focus() == this ? selection_color()
                                      : fl_color_average(selection_color(), color(), 0.6f))
        : R % 2 ? fl_color_average(color(), FL_FOREGROUND_COLOR, 0.97f)
                : color();
    fl_push_clip(X, Y, W, H);
    fl_color(back);
    fl_rectf(X, Y, W, H);

    const Column::Kind kind = column(C).kind;
    if (kind == Column::Kind::Check) {
        drawCheckBox(X, Y, W, H, isChecked && isChecked(R));
    } else if (kind == Column::Kind::Button) {
        const std::string label = cellText ? cellText(R, C) : "";
        if (!label.empty()) {
            const bool down = pressedInside_ && pressed_ == Cell{R, C};
            const bool active = buttonActive(R, C);
            fl_draw_box(down ? FL_DOWN_BOX : FL_UP_BOX, X + 3, Y + 2, W - 6, H - 4,
                        down ? fl_darker(FL_BACKGROUND_COLOR) : FL_BACKGROUND_COLOR);
            fl_color(active ? FL_FOREGROUND_COLOR : fl_inactive(FL_FOREGROUND_COLOR));
            fl_font(labelfont(), labelsize());
            fl_draw(label.c_str(), X + 3 + (down ? 1 : 0), Y + 2 + (down ? 1 : 0), W - 6, H - 4,
                    FL_ALIGN_CENTER | FL_ALIGN_CLIP);
        }
    } else if (cellText) {
        const std::string text = cellText(R, C);
        const Fl_Color wanted = cellColor ? cellColor(R, C) : FL_FOREGROUND_COLOR;
        fl_color(chosen ? fl_contrast(FL_FOREGROUND_COLOR, back) : wanted);
        fl_font(labelfont(), labelsize());
        fl_draw(text.c_str(), X + kPad, Y, W - 2 * kPad, H,
                column(C).align | FL_ALIGN_INSIDE | FL_ALIGN_CLIP, nullptr, 0);
    }
    fl_pop_clip();
}

int ListTable::handle(int event) {
    switch (event) {
    case FL_PUSH:
        Fl_Tooltip::exit(this);
        if (Fl::event_button() == FL_LEFT_MOUSE && pushed()) return 1;
        break;
    case FL_DRAG:
        if (pressed_.row >= 0) {
            int R = 0;
            int C = 0;
            ResizeFlag border = RESIZE_NONE;
            const bool inside = cursor2rowcol(R, C, border) == CONTEXT_CELL &&
                                pressed_ == Cell{R, C};
            if (inside != pressedInside_) {
                pressedInside_ = inside;
                redraw();
            }
            return 1;
        }
        if (pressedHeading_ >= 0) return 1;
        break;
    case FL_RELEASE:
        if (pressed_.row >= 0) {
            const Cell cell = pressed_;
            const bool inside = pressedInside_;
            pressed_ = {};
            pressedInside_ = false;
            redraw();
            if (inside && onButton && cell.row < rows() && buttonActive(cell.row, cell.column)) {
                onButton(cell.row, cell.column);
            }
            return 1;
        }
        if (pressedHeading_ >= 0) {
            const int heading = std::exchange(pressedHeading_, -1);
            redraw();
            int R = 0;
            int C = 0;
            ResizeFlag border = RESIZE_NONE;
            if (cursor2rowcol(R, C, border) == CONTEXT_COL_HEADER && C == heading) {
                if (column(heading).kind == Column::Kind::Check) onCheckAll();
                else onHeading(heading);
            }
            return 1;
        }
        if (resizingColumn_) {
            resizingColumn_ = false;
            const int handled = Fl_Table::handle(event);
            fitColumns();
            return handled;
        }
        break;
    case FL_KEYBOARD:
        if (Fl::focus() == this && pressedKey()) return 1;
        break;
    case FL_FOCUS:
    case FL_UNFOCUS:
        redraw();
        return 1;
    case FL_ENTER:
        Fl_Table::handle(event);
        return 1;
    case FL_MOVE:
        Fl_Table::handle(event);
        showTip();
        return 1;
    case FL_MOUSEWHEEL: {
        const int handled = Fl_Table::handle(event);
        // Another row is under the mouse now.
        showTip();
        return handled;
    }
    case FL_LEAVE:
        tipCell_ = {};
        Fl_Tooltip::exit(this);
        break;
    default:
        break;
    }
    return Fl_Table::handle(event);
}

bool ListTable::pushed() {
    int R = 0;
    int C = 0;
    ResizeFlag border = RESIZE_NONE;
    const TableContext context = cursor2rowcol(R, C, border);
    if (context == CONTEXT_COL_HEADER) {
        if (border != RESIZE_NONE) {
            resizingColumn_ = true;
            const int resized = border == RESIZE_COL_LEFT ? C - 1 : C;
            // From now on the user decides how wide it is.
            if (resized >= 0 && column(resized).stretch) stretches_ = false;
            return false;
        }
        if (column(C).kind == Column::Kind::Check ? static_cast<bool>(onCheckAll)
                                                  : static_cast<bool>(onHeading)) {
            pressedHeading_ = C;
            redraw();
        }
        return true;
    }
    if (context != CONTEXT_CELL) return false;

    take_focus();
    const Column::Kind kind = column(C).kind;
    if (kind == Column::Kind::Button && buttonActive(R, C) && cellText &&
        !cellText(R, C).empty()) {
        pressed_ = {R, C};
        pressedInside_ = true;
        redraw();
        return true;
    }
    // The callbacks may change the rows, so the box is ticked first.
    if (kind == Column::Kind::Check && onCheck) onCheck(R);
    moveTo(R);
    redraw();
    if (kind == Column::Kind::Text && Fl::event_clicks() == 1 && onOpen) {
        Fl::event_clicks(0);
        onOpen(R);
    }
    return true;
}

bool ListTable::pressedKey() {
    const int page = std::max(1, rowsInView() - 1);
    switch (Fl::event_key()) {
    case FL_Up: moveTo(selected_ - 1); return true;
    case FL_Down: moveTo(selected_ + 1); return true;
    case FL_Page_Up: moveTo(selected_ - page); return true;
    case FL_Page_Down: moveTo(selected_ + page); return true;
    case FL_Home: moveTo(0); return true;
    case FL_End: moveTo(rows() - 1); return true;
    case ' ':
        if (selected_ < 0 || !onCheck) return false;
        onCheck(selected_);
        redraw();
        return true;
    case FL_Enter:
    case FL_KP_Enter:
        if (selected_ < 0 || !onOpen) return false;
        onOpen(selected_);
        return true;
    default: return false;
    }
}

void ListTable::showTip() {
    int R = 0;
    int C = 0;
    ResizeFlag border = RESIZE_NONE;
    const TableContext context = cursor2rowcol(R, C, border);
    const bool heading = context == CONTEXT_COL_HEADER && C >= 0 && C < cols();
    if (context != CONTEXT_CELL && !heading) {
        tipCell_ = {};
        Fl_Tooltip::exit(this);
        return;
    }
    if (heading) R = -1;
    if (tipCell_ == Cell{R, C}) return;
    tipCell_ = {R, C};

    int X = 0;
    int Y = 0;
    int W = 0;
    int H = 0;
    find_cell(context, std::max(0, R), C, X, Y, W, H);
    tipText_ = heading ? column(C).tip : cellTip ? cellTip(R, C) : "";
    if (!heading && tipText_.empty() && column(C).kind == Column::Kind::Text && cellText) {
        const std::string text = cellText(R, C);
        fl_font(labelfont(), labelsize());
        if (fl_width(text.c_str()) > W - 2 * kPad) tipText_ = text;
    }
    Fl_Tooltip::exit(this);
    if (!tipText_.empty()) {
        Fl_Tooltip::enter_area(this, X - x(), Y - y(), W, H, tipText_.c_str());
    }
}

} // namespace verdad
