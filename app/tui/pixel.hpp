#pragma once
#include <ftxui/component/component.hpp>
#include <ftxui/screen/terminal.hpp>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace fcc::tui {
// FTXUI owns the tabs and measures their actual rectangles. The host only
// handles the free caption area, window buttons and sub-cell drawing.
struct PixelHost {
    ftxui::Dimensions size{100,30};
    static constexpr int logoColumns=12,buttonColumns=4,rightMargin=1;
    static constexpr int controlColumns=3*buttonColumns+rightMargin;
    ftxui::Box tabs{},selected{},headline{},recent{};
    int selectedRecord=-1;
    // FTXUI owns the layout in both hosts. In a console one cell carries
    // two vertical samples. A native window displays the finer grid directly.
    struct Surface {
        int left,top,width,height;
        std::vector<uint32_t> pixels;
    };
    int cell=1,row=2;
    int headingCell()const{return cell==1?1:cell+(pixelFont?6:cell/3);}
    std::vector<Surface> surfaces;
    int introMs=-1;
    bool closed=false,pixelFont=false;
    void run(const ftxui::Component& root,const std::function<bool()>& tick,
             const std::function<bool()>& afterDraw,const std::function<void()>& close,
             const std::atomic_bool& animating);
};
}
