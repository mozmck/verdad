#ifndef VERDAD_LIST_TABLE_H
#define VERDAD_LIST_TABLE_H

#include <FL/Fl_Table.H>

#include <functional>
#include <string>
#include <vector>

namespace verdad {

/// A list of rows with headings that stay in place. Cells hold text, a check
/// box or a push button. One row is selected. The list doesn't hold any data:
/// it asks for what it draws, so thousands of rows cost nothing.
class ListTable : public Fl_Table {
public:
    struct Column {
        enum class Kind { Text, Check, Button };
        std::string title;
        int width = 80;               ///< At text size 14; grows with the font.
        Kind kind = Kind::Text;
        Fl_Align align = FL_ALIGN_LEFT;
        bool stretch = false;         ///< Takes the room that is left.
        std::string tip;              ///< The tooltip of the heading.
    };

    ListTable(int X, int Y, int W, int H);

    void setColumns(std::vector<Column> columns);
    void setHeadings(bool shown);

    /// Call when the rows have changed. Keeps the scroll position.
    void setRowCount(int count);

    int selected() const { return selected_; }
    /// Scrolls no further than needed to see the row. -1 selects nothing.
    /// Doesn't call onSelect.
    void select(int row);

    /// Shows an arrow in the heading; -1 for none.
    void setSort(int column, bool descending);

    /// Drawn in the middle of the list while it has no rows.
    void setEmptyText(const std::string& text);

    std::function<std::string(int row, int column)> cellText;
    std::function<bool(int row)> isChecked;
    std::function<bool(int row, int column)> isButtonActive;
    /// The colour of the text, FL_FOREGROUND_COLOR if not set.
    std::function<Fl_Color(int row, int column)> cellColor;
    /// Text for a tooltip. Without one, text that is cut off gets a tooltip.
    std::function<std::string(int row, int column)> cellTip;

    std::function<void(int row)> onSelect;
    std::function<void(int row)> onCheck;          ///< Check box or space bar.
    std::function<void(int row, int column)> onButton;
    std::function<void(int row)> onOpen;           ///< Double click or Enter.
    std::function<void(int column)> onHeading;     ///< Set it to allow sorting.
    /// Set both for a check box in the heading that stands for all rows.
    std::function<bool()> areAllChecked;
    std::function<void()> onCheckAll;

    int handle(int event) override;
    void resize(int X, int Y, int W, int H) override;

protected:
    void draw() override;
    void draw_cell(TableContext context, int R, int C, int X, int Y, int W, int H) override;

private:
    struct Cell {
        int row = -1;
        int column = -1;
        bool operator==(const Cell& other) const {
            return row == other.row && column == other.column;
        }
    };

    const Column& column(int index) const { return columns_[static_cast<size_t>(index)]; }
    void updateFont();
    void fitColumns();
    void drawHeading(int C, int X, int Y, int W, int H);
    void drawCheckBox(int X, int Y, int W, int H, bool checked);
    void drawBody(int R, int C, int X, int Y, int W, int H);
    bool buttonActive(int row, int column) const;
    bool pushed();
    bool pressedKey();
    void moveTo(int row);
    void showTip();
    int rowsInView();

    std::vector<Column> columns_;
    std::string emptyText_;
    std::string tipText_;
    Cell tipCell_;
    Cell pressed_;           ///< The button that the mouse went down on.
    bool pressedInside_ = false;
    int pressedHeading_ = -1;
    bool resizingColumn_ = false;
    bool stretches_ = true;
    int selected_ = -1;
    int sortColumn_ = -1;
    bool sortDescending_ = false;
    int fontSize_ = 0;
    Fl_Font font_ = 0;
};

} // namespace verdad

#endif // VERDAD_LIST_TABLE_H
