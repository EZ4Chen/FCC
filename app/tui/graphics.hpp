#pragma once
#include "service.hpp"
#include "pixel.hpp"
#include "theme.hpp"
#include "factory_art.hpp"
#include <ftxui/dom/node.hpp>

namespace fcc::tui {
namespace graphics {
using Rgb=uint32_t;
inline Rgb value(Color c){
    for(auto [key,code]:paletteRgb)if(c==key)return Rgb(code);
    return 0;
}
inline Rgb blend(Rgb a,Rgb b,int amount){
    Rgb out=0;
    for(int i:{0,8,16}){
        int x=(a>>i)&255,y=(b>>i)&255;
        out|=Rgb(x+(y-x)*amount/100)<<i;
    }
    return out;
}
struct Raster {
    int w,h;
    vector<Rgb> data;
    Raster(int width,int height):w(width),h(height),data(size_t(w)*h,value(ink)){}
    void box(int x,int y,int width,int height,Rgb color){
        int l=max(0,x),r=min(w,x+width);
        if(l>=r)return;
        for(int i=max(0,y);i<min(h,y+height);++i)
            fill_n(data.begin()+size_t(i)*w+l,r-l,color);
    }
    void dot(int x,int y,Rgb c){box(x,y,1,1,c);}
};

// Both renderers use the bounds FTXUI assigned this frame. Resizing changes
// the drawing resolution, never the trial, its coordinates or its aspect.
class Graphic final:public Node {
    PixelHost& host;
    function<void(Raster&)> draw;
public:
    Graphic(PixelHost& h,function<void(Raster&)> fn):host(h),draw(move(fn)){}
    void Render(Screen& screen)override{
        auto b=Box::Intersection(box_,{0,screen.dimx()-1,0,screen.dimy()-1});
        if(b.IsEmpty())return;
        Raster frame((b.x_max-b.x_min+1)*host.cell,(b.y_max-b.y_min+1)*host.row);
        draw(frame);
        if(host.cell>1){
            host.surfaces.push_back({b.x_min*host.cell,b.y_min*host.row,frame.w,frame.h,move(frame.data)});
            return;
        }
        auto colorAt=[&](int x,int y){
            auto c=frame.data[size_t(y)*frame.w+x];
            return Color::RGB(uint8_t(c>>16),uint8_t(c>>8),uint8_t(c));
        };
        for(int y=0;y<frame.h;y+=2)for(int x=0;x<frame.w;++x){
            auto& p=screen.PixelAt(b.x_min+x,b.y_min+y/2);
            p.foreground_color=colorAt(x,y);
            p.background_color=colorAt(x,y+1);
            p.character=p.foreground_color==p.background_color?" ":"▀";
        }
    }
};
inline Element picture(PixelHost& host,function<void(Raster&)> f){
    return make_shared<Graphic>(host,move(f))|flex;
}
inline void factory(Raster& r){
    constexpr int width=int(size(art::rows[0])),height=int(size(art::rows));
    const auto bg=value(ink);
    double scale=min(double(r.w)/width,double(r.h)/height);
    int w=max(1,int(width*scale)),h=max(1,int(height*scale));
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        auto index=art::rows[(2*y+1)*height/(2*h)][(2*x+1)*width/(2*w)]-'A';
        if(!index)continue;
        auto c=art::colors[index];
        if(bg!=0x0b1117){
            const int brightness=max({c>>16,(c>>8)&255,c&255u});
            c=blend(bg,value((c>>16)>(c&255)?amber:sea),brightness*100/255);
        }
        r.dot((r.w-w)/2+x,(r.h-h)/2+y,c);
    }
}
inline Element budget(PixelHost& host,int used,int limit){
    return picture(host,[=](Raster& r){
        int count=min(32,max(1,r.w/2)),gap=r.w>128?2:r.w>60?1:0;
        int height=max(1,r.h*3/5);
        for(int i=0;i<count;++i){
            int x=r.w*i/count;
            bool lit=limit>0&&int64_t(i+1)*limit<=int64_t(used)*count;
            r.box(x,(r.h-height)/2,r.w*(i+1)/count-x-gap,height,value(lit?sea:stroke));
        }
    })|ftxui::size(HEIGHT,EQUAL,1);
}
inline Element trend(PixelHost& host,const Overview& panel){
    return picture(host,[&](Raster& r){
        auto& points=panel.live.curve;
        if(points.empty())return;
        const auto& first=points.front();
        int step=r.w>=170?2:1,pad=min(3*step,(min(r.w,r.h)-1)/2);
        int right=r.w-pad-1,bottom=r.h-pad-1;
        const auto accent=value(ice),grid=value(stroke);
        for(int i=1;i<=4;++i)
            for(int x=0;x<r.w;x+=4)r.dot(x,bottom*i/4,grid);
        int x=0,y=pad;
        auto span=[&](int end){
            for(int u=x;u<end;u+=4)for(int v=y+3;v<=bottom;v+=4)
                r.dot(u,v,blend(value(ink),accent,36));
            r.box(x,y,end-x+step,step,accent);
        };
        int delta=first.area-points.back().area;
        if(!delta)y=r.h/2;
        for(auto& point:points){
            int u=int(int64_t(point.attempt-first.attempt)*right/max(1,panel.attempts-first.attempt));
            int v=delta?pad+int(int64_t(point.area-first.area)*(pad-bottom)/delta):y;
            span(u);
            r.box(u,y,step,v-y+step,accent);
            x=u;y=v;
        }
        span(right);
        r.box(right-step,y-step,3*step,3*step,value(sea));
    });
}
inline Element floorplan(PixelHost& host,shared_ptr<const SearchPreview> layout){
    return picture(host,[layout=move(layout)](Raster& r){
        auto& plan=*layout;
        int pad=min(r.w,r.h)>50?6:0;
        const double scale=min(double(r.w-2*pad)/max(1,plan.width),double(r.h-2*pad)/max(1,plan.height));
        auto shift=[&](int coordinate){return int(round(scale*coordinate));};
        int w=shift(plan.width),h=shift(plan.height),x0=(r.w-w)/2,y0=(r.h-h)/2;
        const auto grid=value(stroke),bg=value(ink);
        if(pad){
            for(int y=y0;y<y0+h;y+=7)for(int x=x0;x<x0+w;x+=7)r.dot(x,y,grid);
            for(int u:{-1,1})for(int v:{-1,1}){
                int x=(u<0?x0-4:x0+w+2),y=(v<0?y0-4:y0+h+2);
                r.box(x-(u>0?8:0),y,10,2,grid);
                r.box(x,y-(v>0?8:0),2,10,grid);
            }
        }
        using P=SearchPreview;
        const Rgb colors[]={value(sea),value(amber),value(ice),value(orchid)};
        for(auto& a:plan.rects){
            int x=x0+shift(a.x),y=y0+shift(a.y);
            int width=max(1,shift(a.x+a.w)-shift(a.x)),height=max(1,shift(a.y+a.h)-shift(a.y));
            auto c=colors[a.kind];
            const int side=min(width,height);
            if(a.kind==P::Machine||a.kind==P::Beacon){
                if(side<3){r.box(x,y,width,height,c);continue;}
                int gap=side>=7,edge=max(1,side/12);
                width-=gap;height-=gap;
                r.box(x,y,width,height,blend(bg,c,87));
                r.box(x+edge,y+edge,width-2*edge,height-2*edge,blend(bg,c,30));
                int pin=max(1,(side+2)/4);
                r.box(x+(width-pin)/2,y+(height-pin)/2,pin,pin,c);
            }else{
                int tint=a.kind==P::Output?89:side<3?40:37;
                r.box(x,y,width,height,blend(bg,c,tint));
                if(side>=3)r.box(x+1,y+1,width-2,height-2,blend(bg,c,87));
            }
        }
    });
}
} // namespace graphics
} // namespace fcc::tui
