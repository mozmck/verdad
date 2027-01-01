#ifndef VERDAD_FILTER_INPUT_H
#define VERDAD_FILTER_INPUT_H

#include "ui/TextInput.h"

#include <functional>
#include <string>

namespace verdad {

/// A box to type words in that narrow a list. While it is empty it tells what
/// can be typed. Escape or the cross at its right end empties it.
class FilterInput : public TextInput {
public:
    FilterInput(int X, int Y, int W, int H, std::string hint);

    std::function<void()> onChange;
    std::function<void()> onDown;   ///< The down arrow: go to the list.
    std::function<void()> onEnter;

    int handle(int event) override;

protected:
    void draw() override;

private:
    int crossX() const;
    bool overCross() const;
    void clearText();

    std::string hint_;
    bool pressedCross_ = false;
};

} // namespace verdad

#endif // VERDAD_FILTER_INPUT_H
