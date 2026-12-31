#include "desktop.hpp"
#include "tui/pixel.hpp"
#include "tui/theme.hpp"
#include <windows.h>
#include <windowsx.h>
#include <ftxui/component/mouse.hpp>

namespace fcc::tui {
namespace {
constexpr wchar_t family[]=L"Fusion Pixel 12px Mono zh-Hans";
constexpr wchar_t windowClass[]=L"FactoryCC.PixelTerminal";

COLORREF rgb(Color value,Color base){
    if(value==Color::Default)value=base;
    for(auto& [key,hex]:paletteRgb)if(key==value)return RGB(hex>>16,hex>>8,hex);
    return RGB(220,230,235);
}
void fill(HDC dc,int x,int y,int w,int h,COLORREF color){
    RECT box{x,y,x+w,y+h};
    SetDCBrushColor(dc,color);
    FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

// FTXUI measures the navigation in cells. The frame uses the same bounds
// for caption dragging and draws the small logo at native pixel resolution.
struct Window {
    PixelHost& host;
    const Component& root;
    const function<bool()>& tick;
    const function<bool()>& afterDraw;
    const function<void()>& close;
    const atomic_bool& animating;
    HWND handle{};
    HANDLE memory{};
    HFONT font{},headlineFont{};
    int cell=12,row=26;
    UINT interval=0;
    exception_ptr failure{};
    wchar_t surrogate{};

    ~Window(){
        if(handle)DestroyWindow(handle);
        if(font)DeleteObject(font);
        if(headlineFont)DeleteObject(headlineFont);
        if(memory)RemoveFontMemResourceEx(memory);
    }
    void install(){
        host.cell=cell;host.row=row;
        if(!host.pixelFont){
            auto regular=[&](int unit){
                return CreateFontW(-row*unit/cell,unit,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_ONLY_PRECIS,
                    CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,FIXED_PITCH|FF_MODERN,L"NSimSun");
            };
            font=regular(cell);headlineFont=regular(host.headingCell());
            ensure(font&&headlineFont,tr("终端字体创建失败","Could not create the terminal font"));
            return;
        }
        auto bytes=pixelFont();
        DWORD count=0;
        memory=AddFontMemResourceEx(bytes.data(),DWORD(bytes.size()),nullptr,&count);
        ensure(memory&&count,tr("无法加载内置像素字体","Could not load the embedded pixel font"));
        auto fusion=[](int unit){
            return CreateFontW(-unit*2,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_ONLY_PRECIS,
                CLIP_DEFAULT_PRECIS,NONANTIALIASED_QUALITY,FIXED_PITCH|FF_MODERN,family);
        };
        font=fusion(cell);headlineFont=fusion(host.headingCell());
        ensure(font&&headlineFont,tr("像素字体创建失败","Could not create the pixel font"));
    }
    void resize(){
        RECT rect{};
        GetClientRect(handle,&rect);
        host.size={max(1,int(rect.right)/cell),max(1,int(rect.bottom)/row)};
    }
    int titleHeight()const{return 3*row;}
    // One physical square for both painting and hit testing. The space
    // between the buttons is part of the draggable caption.
    RECT buttonRect(int part,int width)const{
        const int pitch=PixelHost::buttonColumns*cell,inset=cell/3;
        const int side=pitch-2*inset;
        const int index=part==HTCLOSE?1:part==HTMAXBUTTON?2:3;
        const int x=width-PixelHost::rightMargin*cell-index*pitch+inset;
        const int y=(titleHeight()-side)/2;
        return {x,y,x+side,y+side};
    }
    static bool isButton(int hit){return hit==HTMINBUTTON||hit==HTMAXBUTTON||hit==HTCLOSE;}
    int hoverButton=0,pressedButton=0;

    // This is the app icon redrawn on a 22 x 22 grid. Use integer steps for
    // the two sawtooth roofs and the three conveyor chevrons at every DPI.
    void factory(HDC dc,int x,int y,int unit){
        const auto green=RGB(0,113,96),white=RGB(252,255,252),gold=RGB(255,193,77);
        auto rect=[&](int a,int b,int w,int h,COLORREF color){
            fill(dc,x+a*unit,y+b*unit,w*unit,h*unit,color);
        };
        rect(3,0,16,22,green);rect(1,1,20,20,green);rect(0,3,22,16,green);
        rect(3,3,4,8,white);
        for(int roof:{7,13})for(int i=0;i<6;++i){
            int top=9-(i*3+2)/5;
            rect(roof+i,top,1,11-top,white);
        }
        rect(5,13,12,6,gold);rect(3,15,16,2,gold);rect(4,14,14,4,gold);
        for(int a:{5,9,13})for(int b=0;b<4;++b)
            rect(a+min(b,3-b),14+b,2,1,green);
    }
    void brand(HDC dc,int width,int height){
        if(host.introMs>=0&&host.introMs<streamMs)return;
        const int logoWidth=PixelHost::logoColumns*cell;
        const int unit=max(1,min(titleHeight()/30,logoWidth/57));
        const int left=(logoWidth-48*unit)/2;
        Mark mark(host.introMs<0?int(introDuration.count()):host.introMs,host.size.dimx);
        if(mark.travel>.7){
            const int scale=clamp(int(unit*(mark.travel-.7)/.3+.5),1,unit);
            factory(dc,left+11*(unit-scale),(titleHeight()-22*scale)/2,scale);
        }
        int x=mark.across((host.size.dimx-mark.columns)/2*cell,left+28*unit);
        int w=mark.raised(mark.columns*cell,20*unit),h=mark.raised(4*row,8*unit);
        // Glide above the tab labels. Settle into their baseline only when
        // the entire monogram is inside its reserved caption rectangle.
        const int clearance=max(1,logoWidth-left-48*unit);
        const auto settle=Mark::ease(double(logoWidth-x-w)/clearance);
        int y=mark.raised((host.size.dimy-6)/2*row,(row-8*unit)/2)+int(row*settle+.5);
        if(y<titleHeight()&&y+h>row)
            fill(dc,x-cell/6,y,w+cell/3,min(h,titleHeight()-y),rgb(rail,ink));
        for(int j=0;j<8;++j)for(int i=0;i<mark.columns;++i){
            if(!mark.on(i,j))continue;
            int a=x+i*w/mark.columns,b=y+j*h/8;
            if(a>=width||b>=height)continue;
            fill(dc,a,b,x+(i+1)*w/mark.columns-a,y+(j+1)*h/8-b,
                 rgb(i<mark.columns-13?sea:ice,paper));
        }
    }
    void caption(HDC dc,int width,int height){
        const int h=titleHeight(),t=max(1,cell/6);
        if(host.introMs<0||host.introMs>=printStartMs){
            int rest=host.size.dimx*cell;
            if(rest<width)fill(dc,rest,0,width-rest,h,rgb(rail,ink));
            fill(dc,0,h-t,width,t,rgb(stroke,ink));
            const auto& active=host.selected;
            fill(dc,active.x_min*cell,h-2*t,(active.x_max-active.x_min+1)*cell,2*t,rgb(sea,paper));
        }
        brand(dc,width,height);
        for(int part:{HTMINBUTTON,HTMAXBUTTON,HTCLOSE}){
            const auto rect=buttonRect(part,width);
            const int side=rect.right-rect.left;
            bool over=part==hoverButton,down=over&&part==pressedButton;
            const auto face=over&&part==HTCLOSE?(down?RGB(157,38,54):RGB(196,56,71)):
                            rgb(down?sea:over?hover:dock,rail);
            fill(dc,rect.left,rect.top,side,side,face);
            auto color=rgb(over?(down&&part!=HTCLOSE?ink:paper):soft,paper);
            int s=8*t,x=rect.left+(side-s)/2,y=rect.top+(side-s)/2;
            auto square=[&](int a,int b,int side){
                fill(dc,a,b,side,t,color);fill(dc,a,b+side-t,side,t,color);
                fill(dc,a,b,t,side,color);fill(dc,a+side-t,b,t,side,color);
            };
            if(part==HTMINBUTTON)fill(dc,x,y+s/2,s,t,color);
            else if(part==HTCLOSE){
                for(int i=0;i<8;++i){
                    fill(dc,x+i*t,y+i*t,t,t,color);
                    fill(dc,x+(7-i)*t,y+i*t,t,t,color);
                }
            }else if(IsZoomed(handle)){
                fill(dc,x+2*t,y,6*t,t,color);fill(dc,x+7*t,y,t,6*t,color);
                square(x,y+2*t,6*t);
            }else square(x,y,s);
        }
    }
    int hitTest(POINT pt)const{
        RECT rc{};
        GetClientRect(handle,&rc);
        const int grip=max(5,cell/3);
        if(!IsZoomed(handle)){
            bool left=pt.x<grip,right=pt.x>=rc.right-grip;
            if(pt.y<grip)return left?HTTOPLEFT:right?HTTOPRIGHT:HTTOP;
            if(pt.y>=rc.bottom-grip)return left?HTBOTTOMLEFT:right?HTBOTTOMRIGHT:HTBOTTOM;
            if(left||right)return left?HTLEFT:HTRIGHT;
        }
        if(pt.y>=titleHeight())return HTCLIENT;
        for(int part:{HTMINBUTTON,HTMAXBUTTON,HTCLOSE}){
            const auto rect=buttonRect(part,rc.right);
            if(PtInRect(&rect,pt))return part;
        }
        if(host.introMs<0&&host.tabs.Contain(pt.x/cell,pt.y/row))return HTCLIENT;
        return HTCAPTION;
    }
    void hot(int part){
        int next=isButton(part)?part:0;
        if(hoverButton==next)return;
        hoverButton=next;
        InvalidateRect(handle,nullptr,FALSE);
    }
    void releaseButton(int part){
        int button=exchange(pressedButton,0);
        if(GetCapture()==handle)ReleaseCapture();
        hot(0);
        if(button!=part)return;
        int command=button==HTCLOSE?SC_CLOSE:button==HTMINBUTTON?SC_MINIMIZE:
                    IsZoomed(handle)?SC_RESTORE:SC_MAXIMIZE;
        SendMessageW(handle,WM_SYSCOMMAND,command,0);
    }
    void paint(HDC dc,int width,int height){
        resize();
        auto [cols,rows]=host.size;
        host.surfaces.clear();
        Screen grid(cols,rows);
        Render(grid,root->Render());
        SelectObject(dc,font);
        SetBkMode(dc,TRANSPARENT);
        fill(dc,0,0,width,height,rgb(ink,ink));
        const auto cursor=grid.cursor();
        // Paint backgrounds first. A two-cell-high history row can then
        // center its label between the two terminal baselines.
        for(int y=0;y<rows;++y){
            for(int x=0;x<cols;){
                const auto& p=grid.PixelAt(x,y);
                const auto bg=p.inverted?rgb(p.foreground_color,paper):rgb(p.background_color,ink);
                int end=x+1;
                while(end<cols){
                    const auto& next=grid.PixelAt(end,y);
                    if(next.inverted!=p.inverted||(p.inverted?next.foreground_color!=p.foreground_color:
                                                           next.background_color!=p.background_color))break;
                    ++end;
                }
                if(bg!=rgb(ink,ink))fill(dc,x*cell,y*row,(end-x)*cell,row,bg);
                x=end;
            }
        }
        const auto& records=host.recent;
        if(host.selectedRecord>=0&&records.y_max>records.y_min&&host.introMs<0)
            fill(dc,records.x_min*cell,(records.y_min+2*host.selectedRecord)*row,max(2,cell/6),2*row,rgb(sea,paper));
        for(int y=0;y<rows;++y){
            const bool centered=records.y_max>records.y_min&&y>=records.y_min&&y<=records.y_max&&
                                (y-records.y_min)%2==0;
            for(int x=0;x<cols;++x){
                const auto& p=grid.PixelAt(x,y);
                const auto& c=p.character;
                int left=x*cell,top=y*row+(centered?row/2:0),span=string_width(c)>1?2:1;
                const bool big=host.headline.x_max>host.headline.x_min&&host.headline.Contain(x,y);
                int unitWidth=cell,unitHeight=row;
                if(big){
                    unitWidth=host.headingCell();unitHeight=unitWidth*row/cell;
                    left=host.headline.x_min*cell+(x-host.headline.x_min)*unitWidth;
                    top-=(unitHeight-row)/2;
                    SelectObject(dc,headlineFont);
                }
                auto fg=rgb(p.foreground_color,paper),bg=rgb(p.background_color,ink);
                if(p.inverted)swap(fg,bg);
                // These glyphs are full-width in the CJK typeface but a
                // terminal draws them as a connected, one-cell-wide shape.
                if(c=="●"||c=="○"){
                    int unit=cell/6,base=top+(row-5*unit)/2;
                    fill(dc,left+unit,base,4*unit,5*unit,fg);
                    fill(dc,left,base+unit,cell,3*unit,fg);
                    if(c=="○"){
                        fill(dc,left+2*unit,base+unit,2*unit,3*unit,bg);
                        fill(dc,left+unit,base+2*unit,4*unit,unit,bg);
                    }
                }else if(c=="■"||c=="□"){
                    const int side=max(4,cell-2),y0=top+(row-side)/2;
                    fill(dc,left+1,y0,side,side,fg);
                    if(c=="□")fill(dc,left+2,y0+1,side-2,side-2,bg);
                }else if(c=="↑"||c=="↓"){
                    int unit=cell/6,base=top+(row-7*unit)/2;
                    fill(dc,left+2*unit,base,2*unit,7*unit,fg);
                    fill(dc,left+unit,base+(c=="↑"?1:5)*unit,4*unit,unit,fg);
                    fill(dc,left,base+(c=="↑"?2:4)*unit,cell,unit,fg);
                }else if(c=="█"||c=="▀"||c=="▄"){
                    // With odd row heights the lower half owns the extra pixel.
                    int first=c=="▄"?unitHeight/2:0,last=c=="▀"?unitHeight/2:unitHeight;
                    fill(dc,left,top+first,unitWidth,last-first,fg);
                }else if(c=="─")fill(dc,left,top+row/2,cell,2,fg);
                else if(c=="│")fill(dc,left+cell/2,top,2,row,fg);
                else if(c=="╭"||c=="╮"||c=="╰"||c=="╯"){
                    bool right=c=="╮"||c=="╯",bottom=c=="╰"||c=="╯";
                    fill(dc,left+(right?0:cell/2),top+row/2,right?cell/2+2:cell-cell/2,2,fg);
                    fill(dc,left+cell/2,top+(bottom?0:row/2),2,bottom?row/2+2:row-row/2,fg);
                }else if(c!=" "&&!c.empty()){
                    auto glyph=ftxui::to_wstring(c=="›"?string(">"):c);
                    SIZE ext{};
                    GetTextExtentPoint32W(dc,glyph.data(),int(glyph.size()),&ext);
                    SetTextColor(dc,fg);
                    RECT clip{left,top,left+span*unitWidth,top+unitHeight};
                    ExtTextOutW(dc,left+(span*unitWidth-ext.cx)/2,top+(unitHeight-ext.cy)/2,ETO_CLIPPED,
                                &clip,glyph.data(),UINT(glyph.size()),nullptr);
                }
                if(big)SelectObject(dc,font);
                if((cursor.shape!=Screen::Cursor::Hidden&&cursor.x==x&&cursor.y==y)||p.underlined)
                    fill(dc,left,top+row-2,cell,2,fg);
                x+=span-1;
            }
        }
        // Paint inside the cell rectangles reserved by the same scene graph.
        // The intro reveals each raster with the rows around it.
        for(auto& s:host.surfaces){
            int bottom=height;
            if(host.introMs>=0)
                bottom=titleHeight()+int(double(height-titleHeight())*(host.introMs-printStartMs-liftMs)/(travelMs-liftMs));
            if(bottom<=s.top)continue;
            BITMAPINFO info{};
            auto& h=info.bmiHeader;
            h.biSize=sizeof(h);h.biWidth=s.width;h.biHeight=-s.height;
            h.biPlanes=1;h.biBitCount=32;h.biCompression=BI_RGB;
            int saved=SaveDC(dc);
            IntersectClipRect(dc,0,0,width,bottom);
            SetDIBitsToDevice(dc,s.left,s.top,s.width,s.height,0,0,0,s.height,s.pixels.data(),&info,DIB_RGB_COLORS);
            RestoreDC(dc,saved);
        }
        caption(dc,width,height);
    }
    void schedule(){
        UINT ms=animating?16:200;
        if(interval!=ms){SetTimer(handle,1,ms,nullptr);interval=ms;}
    }
    void draw(){
        PAINTSTRUCT ps{};
        HDC dc=BeginPaint(handle,&ps);
        RECT area{};GetClientRect(handle,&area);
        if(area.right>0&&area.bottom>0){
            HDC buffer=CreateCompatibleDC(dc);
            HBITMAP bitmap=CreateCompatibleBitmap(dc,area.right,area.bottom);
            auto prior=SelectObject(buffer,bitmap);
            try{
                paint(buffer,area.right,area.bottom);
                BitBlt(dc,0,0,area.right,area.bottom,buffer,0,0,SRCCOPY);
            }catch(...){failure=current_exception();host.closed=true;}
            SelectObject(buffer,prior);
            DeleteObject(bitmap);DeleteDC(buffer);
        }
        EndPaint(handle,&ps);
        if(!host.closed&&afterDraw())InvalidateRect(handle,nullptr,FALSE);
        schedule();
    }
    void send(Event event){
        root->OnEvent(move(event));
        InvalidateRect(handle,nullptr,FALSE);
    }
    void mouse(UINT msg,WPARAM wp,LPARAM lp){
        POINT pos{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if(pressedButton){
            if(msg==WM_LBUTTONUP)releaseButton(hitTest(pos));
            else if(msg==WM_MOUSEMOVE)hot(hitTest(pos)==pressedButton?pressedButton:0);
            return;
        }
        if(msg==WM_MOUSEMOVE)hot(0);
        Mouse m;
        if(msg==WM_MOUSEWHEEL){
            ScreenToClient(handle,&pos);
            m.button=GET_WHEEL_DELTA_WPARAM(wp)>0?Mouse::WheelUp:Mouse::WheelDown;
        }else if(msg==WM_LBUTTONDOWN){
            SetCapture(handle);m.button=Mouse::Left;
        }else if(msg==WM_LBUTTONUP){
            m.button=Mouse::Left;m.motion=Mouse::Released;
        }else{
            m.motion=Mouse::Moved;
            if(msg==WM_MOUSELEAVE)pos={-1,-1};
            else{
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,handle,0};
                TrackMouseEvent(&track);
                if(wp&MK_LBUTTON)m.button=Mouse::Left;
            }
        }
        m.x=pos.x<0?-1:pos.x/cell;
        m.y=pos.y<0?-1:pos.y/row;
        m.shift=wp&MK_SHIFT;m.control=wp&MK_CONTROL;
        send(Event::Mouse("",m));
        if(msg==WM_LBUTTONUP)ReleaseCapture();
    }
    void key(WPARAM keycode){
        switch(keycode){
        case VK_ESCAPE:send(Event::Escape);break;
        case VK_TAB:send(GetKeyState(VK_SHIFT)<0?Event::TabReverse:Event::Tab);break;
        case VK_RETURN:send(Event::Return);break;
        case VK_BACK:send(Event::Backspace);break;
        case VK_DELETE:send(Event::Delete);break;
        case VK_HOME:send(Event::Home);break;
        case VK_END:send(Event::End);break;
        case VK_PRIOR:send(Event::PageUp);break;
        case VK_NEXT:send(Event::PageDown);break;
        case VK_UP:send(Event::ArrowUp);break;
        case VK_DOWN:send(Event::ArrowDown);break;
        case VK_LEFT:send(Event::ArrowLeft);break;
        case VK_RIGHT:send(Event::ArrowRight);break;
        case VK_F1:send(Event::F1);break;
        case 'C':
            if(GetKeyState(VK_CONTROL)<0&&GetKeyState(VK_MENU)>=0)send(Event::CtrlC);
            break;
        case 'V':
            if(GetKeyState(VK_CONTROL)<0&&OpenClipboard(handle)){
                wstring input;
                if(auto data=GetClipboardData(CF_UNICODETEXT)){
                    if(auto textPtr=static_cast<const wchar_t*>(GlobalLock(data))){
                        input.assign(textPtr,wcsnlen(textPtr,min<size_t>(32767,GlobalSize(data)/sizeof(wchar_t))));
                        GlobalUnlock(data);
                    }
                }
                CloseClipboard();
                auto end=input.find_first_of(L"\r\n");
                if(!input.empty())send(Event::Character(utf8(input.substr(0,end))));
            }
            break;
        }
    }
    LRESULT message(UINT msg,WPARAM wp,LPARAM lp){
        switch(msg){
        // Keep WS_OVERLAPPEDWINDOW and the system move/resize loop. Only
        // the drawing of the caption and its buttons belongs to FactoryCC.
        case WM_NCCALCSIZE:{
            if(wp&&IsZoomed(handle)){
                auto& r=reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0];
                MONITORINFO mi{sizeof(mi)};
                if(GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&mi))r=mi.rcWork;
            }
            return 0;
        }
        case WM_NCACTIVATE:return DefWindowProcW(handle,msg,wp,-1);
        case WM_NCHITTEST:{
            POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            ScreenToClient(handle,&pt);
            return hitTest(pt);
        }
        case WM_NCMOUSEMOVE:{
            hot(int(wp));
            TRACKMOUSEEVENT track{sizeof(track),TME_NONCLIENT|TME_LEAVE,handle,0};
            TrackMouseEvent(&track);
            break;
        }
        case WM_NCMOUSELEAVE:hot(0);break;
        case WM_NCLBUTTONDOWN:case WM_NCLBUTTONDBLCLK:
            if(isButton(int(wp))){
                pressedButton=int(wp);
                hot(pressedButton);
                SetCapture(handle);
                InvalidateRect(handle,nullptr,FALSE);
                return 0;
            }
            break;
        case WM_NCLBUTTONUP:if(pressedButton){releaseButton(int(wp));return 0;}break;
        case WM_CAPTURECHANGED:
            if(pressedButton){pressedButton=0;hot(0);}
            break;
        case WM_PAINT:draw();return 0;
        case WM_PRINT:
            if(!(lp&PRF_CLIENT))return DefWindowProcW(handle,msg,wp,lp);
            [[fallthrough]];
        case WM_PRINTCLIENT:{
            RECT area{};GetClientRect(handle,&area);
            auto dc=reinterpret_cast<HDC>(wp);
            int state=SaveDC(dc);
            paint(dc,area.right,area.bottom);
            RestoreDC(dc,state);
            if(afterDraw())InvalidateRect(handle,nullptr,FALSE);
            schedule();
            return 0;
        }
        case WM_ERASEBKGND:return 1;
        case WM_GETMINMAXINFO:{
            auto info=reinterpret_cast<MINMAXINFO*>(lp);
            info->ptMinTrackSize={cell*64,row*22};return 0;
        }
        case WM_CLOSE:close();InvalidateRect(handle,nullptr,FALSE);return 0;
        case WM_TIMER:if(tick())send(Event::Custom);return 0;
        case WM_MOUSEMOVE:case WM_MOUSELEAVE:case WM_LBUTTONUP:case WM_LBUTTONDOWN:case WM_MOUSEWHEEL:
            mouse(msg,wp,lp);return 0;
        case WM_KEYDOWN:key(wp);return 0;
        case WM_CHAR:
            if(IS_HIGH_SURROGATE(wp))surrogate=wchar_t(wp);
            else if(wp>=32&&wp!=127){
                wstring textValue;
                if(IS_LOW_SURROGATE(wp)&&surrogate)textValue.push_back(surrogate);
                surrogate=0;
                textValue.push_back(wchar_t(wp));
                send(Event::Character(utf8(textValue)));
            }
            return 0;
        }
        return DefWindowProcW(handle,msg,wp,lp);
    }
    static LRESULT CALLBACK process(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE){
            self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->handle=hwnd;
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self)return DefWindowProcW(hwnd,msg,wp,lp);
        const bool wasClosed=self->host.closed;
        LRESULT result=0;
        try{result=self->message(msg,wp,lp);}
        catch(...){self->failure=current_exception();self->host.closed=true;}
        // A sent WM_CLOSE can run inside GetMessage before the first paint.
        // Explicitly wake the loop once the UI has accepted the close.
        if(!wasClosed&&self->host.closed)PostQuitMessage(0);
        return result;
    }
};
} // namespace

void PixelHost::run(const Component& root,const function<bool()>& tick,const function<bool()>& afterDraw,
                    const function<void()>& close,const atomic_bool& animating){
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Window window{*this,root,tick,afterDraw,close,animating};
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    int scale=clamp(min({int(GetDpiForSystem()/48),int((work.right-work.left)/540),
                         int((work.bottom-work.top-44)/312)}),2,4);
    if(pixelFont){
        window.cell=6*scale;window.row=13*scale;
    }else{
        int dpi=int(GetDpiForSystem());
        window.cell=MulDiv(10,dpi,96);
        window.row=MulDiv(19,dpi,96);
    }
    window.install();
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=windowClass;wc.lpfnWndProc=Window::process;
    wc.style=CS_HREDRAW|CS_VREDRAW;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));
    ensure(RegisterClassW(&wc)!=0,tr("无法初始化像素窗口","Could not initialize the pixel window"));
    RECT area{0,0,window.cell*(pixelFont?100:120),window.row*30};
    int width=min(area.right-area.left,work.right-work.left);
    int height=min(area.bottom-area.top,work.bottom-work.top);
    auto hwnd=CreateWindowExW(0,windowClass,L"FactoryCC  " FCC_VERSION,WS_OVERLAPPEDWINDOW,
        work.left+(work.right-work.left-width)/2,work.top+(work.bottom-work.top-height)/2,
        width,height,nullptr,nullptr,wc.hInstance,&window);
    ensure(hwnd,tr("无法打开像素窗口","Could not open the pixel window"));
    SetWindowPos(hwnd,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    ShowWindow(hwnd,SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg{};
    while(GetMessageW(&msg,nullptr,0,0)>0){
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if(window.failure)rethrow_exception(window.failure);
}
} // namespace fcc::tui
