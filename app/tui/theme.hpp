#pragma once
#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/string.hpp>

namespace fcc::tui {
using namespace ftxui;
inline thread_local Color sea,ice,amber,ink,slate,soft,paper,rail,muted,stroke,dock,hover,orchid,danger;
inline thread_local array<pair<Color,int>,14> paletteRgb;
inline void setPalette(string_view theme){
    auto rgb=[](int v){return Color::RGB((v>>16)&255,(v>>8)&255,v&255);};
    // A theme changes only the terminal's semantic colors.
    auto apply=[&](array<int,14> values){
        int i=0;
        for(auto target:{&sea,&ice,&amber,&ink,&slate,&soft,&paper,&rail,&muted,&stroke,&dock,&hover,&orchid,&danger}){
            *target=rgb(values[i]);
            paletteRgb[i]={*target,values[i]};
            ++i;
        }
    };
    if(theme=="amber")apply({0xffbf62,0xffdc9f,0xff9464,0x150f0b,0x342719,0xd4b999,
                               0xffe9cb,0x211a13,0xb39674,0x4c3927,0x302215,0x503522,0xf3a9ae,0xff8e8c});
    else if(theme=="green")apply({0x7df998,0x95e7cd,0xd3ea88,0x07140e,0x143525,0x9bc4a7,
                                    0xdbffdd,0x0b1e15,0x80ab90,0x1e4a37,0x133021,0x235e38,0xc6c5ff,0xff8e8c});
    else apply({0x67e7bc,0x84cbff,0xf6c674,0x0b1117,0x10272a,0x97aeb9,
                0xe3ebeb,0x101a21,0x8097a3,0x2b3d47,0x1a272f,0x1e3c47,0xd9a2ff,0xff8e8c});
}
inline Element line(string s,Color tint=paper){return text(move(s))|color(tint);}
inline Element rule(){return separator()|color(stroke);}
inline Element field(string key,string value,Color tint=paper){
    return hbox({line(move(key),soft)|ftxui::size(WIDTH,EQUAL,18),line(move(value),tint)|xflex});
}
inline Element prompt(string label,string detail={}){
    return hbox({line(">_ ",sea)|bold,line(move(label))|bold,line(move(detail),muted)});
}
inline string clipped(const string& label,int width){
    if(string_width(label)<=width)return label;
    string result;
    for(auto& glyph:Utf8ToGlyphs(label)){
        width-=string_width(glyph);
        if(width<1)break;
        result+=glyph;
    }
    return result+"…";
}

// Keep keyboard focus, pointer hover and a held press distinct. Capture until
// release so dragging off a control cancels the click.
struct Face {
    bool focused,hot,pressed;
    Color background(Color rest)const{return pressed?sea:hot?hover:focused?slate:rest;}
    Color foreground(Color rest)const{return pressed?ink:hot?paper:focused?sea:rest;}
};
class Action final:public ComponentBase {
    Box area;
    bool over=false;
    CapturedMouse held;
    function<Element(Face)> paint;
    function<void()> invoke;
public:
    Action(function<Element(Face)> view,function<void()> action):paint(move(view)),invoke(move(action)){}
    bool Focusable()const override{return true;}
    Element OnRender()override{
        return paint({Focused(),over,over&&bool(held)})|focus|reflect(area);
    }
    bool OnEvent(Event e)override{
        if(!e.is_mouse()){
            if(e==Event::Return||e==Event::Character(' ')){invoke();return true;}
            return false;
        }
        const auto& m=e.mouse();
        over=area.Contain(m.x,m.y);
        if(held&&m.motion==Mouse::Released){
            held.reset();
            if(over)invoke();
            return true;
        }
        if(over&&m.motion==Mouse::Pressed&&m.button==Mouse::Left){
            held=CaptureMouse(e);
            if(held)TakeFocus();
            return bool(held);
        }
        return false;
    }
};
inline Component button(ConstStringRef title,function<void()> action,const Color& tint=paper){
    return Make<Action>([title,accent=&tint](Face f){
        auto label=hbox({line(f.focused||accent==&sea?" › ":"   ",f.pressed?ink:sea),
                         line(*title+" ",f.foreground(*accent))})|bold;
        if(f.focused||f.hot)label=label|bgcolor(f.background(dock));
        return label;
    },move(action));
}
inline Component toggle(string title,bool* value){
    return Make<Action>([title=move(title),value](Face f){
        return hbox({line(f.focused?"› ":"  ",f.pressed?ink:sea),
                     line(*value?"[x] ":"[ ] ",f.pressed?ink:*value?sea:muted),
                     line(title+" ",f.foreground(paper))})|bgcolor(f.background(ink));
    },[value]{*value=!*value;});
}
inline Element commandBar(Elements commands,bool roomy){
    Element row=hbox(move(commands));
    if(roomy)row=vbox({text(""),row,text("")});
    return row|bgcolor(dock);
}
inline string clean(string s){
    for(char& ch:s)if(static_cast<unsigned char>(ch)<32||ch==127)ch=' ';
    return s;
}

// Two pixels per cell. The same columns feed the rising character streams
// and the wordmark. Each half-block locks into its final place from below.
using Bitmap=array<vector<string>,4>;
inline Bitmap wordmark(bool compact){
    static constexpr string_view factory[]={
        "██████ ▄████▄ ▄█████ ██████ ▄████▄ █████▄ ██  ██",
        "██     ██  ██ ██       ██   ██  ██ ██  ██ ▀████▀",
        "█████  ██████ ██       ██   ██  ██ █████▀   ██  ",
        "██     ██  ██ ▀█████   ██   ▀████▀ ██  ██   ██  "};
    static constexpr string_view cc[]={"▄█████ ▄█████","██     ██    ","██     ██    ","▀█████ ▀█████"};
    Bitmap pixels;
    for(int y=0;y<4;++y){
        auto& row=pixels[y];
        row=Utf8ToGlyphs(string(factory[y]));
        // Keep the whole six-cell F, including the spaces on shorter strokes.
        if(compact)row.resize(6);
        row.insert(row.end(),compact?1:2," ");
        auto suffix=Utf8ToGlyphs(string(cc[y]));
        row.insert(row.end(),suffix.begin(),suffix.end());
    }
    return pixels;
}
// Keep the original stream for one second. Close the middle of FACTORY
// around the F and the last two Cs, then move the same pixels into the bar.
inline constexpr int streamMs=1000,foldMs=240,liftMs=480,travelMs=1240;
inline constexpr int printStartMs=streamMs+foldMs;
inline constexpr auto introDuration=chrono::milliseconds(printStartMs+travelMs);
struct Mark {
    int columns;
    double travel,lift;
    static double ease(double t){
        t=clamp(t,0.,1.);
        return t*t*(3.-2.*t);
    }
    Mark(int ms,int width){
        auto fold=ease(double(ms-streamMs)/foldMs);
        const int extra=width<69?0:int(full().front().size())-20;
        columns=20+int(extra*(1.-fold)+.5);
        travel=ease(double(ms-printStartMs)/travelMs);
        // Rise and shrink ahead of the horizontal glide, leaving the
        // freshly printed rows clear as the letters approach the menu.
        lift=ease(double(ms-printStartMs)/liftMs);
    }
    static const Bitmap& full(){
        static const auto pixels=wordmark(false);
        return pixels;
    }
    // Glyphs in the last 13 columns are the two blue Cs. Preserve their
    // widths and the leading F even while the intervening letters collapse.
    bool on(int x,int y)const{
        if(x==columns-14)return false;
        int u=x>=columns-13?int(full().front().size())-(columns-x):x;
        const auto& glyph=full()[y/2][u];
        return glyph=="█"||glyph==(y%2?"▄":"▀");
    }
    int across(int a,int b)const{return int(a+(b-a)*travel+.5);}
    int raised(int a,int b)const{return int(a+(b-a)*lift+.5);}
};
inline Element terminalLogo(bool roomy){
    if(!roomy)return hbox({line(" F",sea),line("CC ",ice)})|bold;
    return vbox({hbox({line(" █▀▀ ",sea),line("▄▀▀ ▄▀▀ ",ice)}),
                 hbox({line(" █▀  ",sea),line("█   █   ",ice)}),
                 hbox({line(" ▀   ",sea),line("▀▀▀ ▀▀▀ ",ice)})});
}
inline Element terminalTransition(int ms,int width,int height,bool roomy,int headerRows){
    const Mark mark(ms,width);
    int left=max(0,mark.across((width-mark.columns)/2,0));
    int top=max(0,mark.raised((height-6)/2,headerRows==3?2:1));
    // Use whole terminal glyphs at each scale. Subsampling a letter into
    // a single cell loses its strokes and can erase both Cs.
    if(!left&&mark.lift==1)return terminalLogo(roomy);
    Element logo;
    if(mark.lift>=.5)logo=terminalLogo(false);
    else{
        Elements rows;
        for(int y=0;y<4;++y){
            Elements row;
            for(int x=0;x<mark.columns;++x){
                bool a=mark.on(x,y*2),b=mark.on(x,y*2+1);
                row.push_back(line(a?(b?"█":"▀"):(b?"▄":" "),x<mark.columns-13?sea:ice));
            }
            rows.push_back(hbox(move(row)));
        }
        logo=vbox(move(rows));
    }
    return vbox({filler()|ftxui::size(HEIGHT,EQUAL,top),
        hbox({filler()|ftxui::size(WIDTH,EQUAL,left),logo|bgcolor(top<headerRows?rail:ink),filler()}),filler()});
}
inline Element startup(int frame,int width,int height){
    static const auto small=wordmark(true);
    constexpr string_view alphabet="01/.*+:#=|><-";
    const int w=min(width,112),h=min(height,26);
    const bool compact=w<69;
    const auto& mark=compact?small:Mark::full();
    const int columns=int(mark.front().size()),left=(w-columns)/2,top=(h-6)/2;
    Elements rows;
    for(int y=0;y<h;++y){
        Elements row;
        int blanks=0;
        auto draw=[&](string glyph,Color tint){
            if(blanks){row.push_back(text(string(blanks,' ')));blanks=0;}
            row.push_back(line(move(glyph),tint));
        };
        for(int x=0;x<w;++x){
            const int seed=(x*71+x*x*23+x*x*x+41)%211;
            const int u=x-left,v=y-top;
            const int tick=frame-seed%5;
            const auto symbol=string(1,alphabet[(seed*7+y*23+frame/2)%alphabet.size()]);
            if(u>=0&&u<columns&&v>=0&&v<4&&mark[v][u]!=" "){
                const int fill=tick-2-4*(3-v);
                const auto& bit=mark[v][u];
                if(fill<0)draw(symbol,fill>=-2?sea:stroke);
                else if(fill<2)draw(bit=="▀"?symbol:"▄",paper);
                else draw(bit,fill<4?paper:u<columns-13?sea:ice);
                continue;
            }
            const bool centerArea=u>=-3&&u<columns+3&&v>=-2&&v<=7;
            if(centerArea&&u>=0&&u<columns&&v>=4&&tick<18){
                const int distance=v-4;
                draw(symbol,distance<1?ice:distance<3?muted:stroke);
                continue;
            }
            const int tail=(frame*(3+seed%4)/4+seed+y)%(h+12);
            if(centerArea||tail>9||seed%3==0){++blanks;continue;}
            draw(symbol,tail==0?sea:tail<3?muted:tail<6?stroke:slate);
        }
        if(blanks)row.push_back(text(string(blanks,' ')));
        rows.push_back(hbox(move(row)));
    }
    Element stream=vbox(move(rows))|center;
    if(frame>=22){
        auto caption=hbox({line(compact?"":"BLUEPRINT COMPILER   ",soft),line("v" FCC_VERSION,amber)});
        stream=dbox({stream,vbox({text(""),text(""),text(""),text(""),text(""),caption})|center});
    }
    return stream|flex|bgcolor(ink);
}
} // namespace fcc::tui
