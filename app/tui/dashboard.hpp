#pragma once
#include "graphics.hpp"
#include <ctime>

namespace fcc::tui {
inline string when(int64_t ms,bool seconds=false){
    const auto value=static_cast<time_t>(ms/1000);
    tm local{};
#ifdef _WIN32
    localtime_s(&local,&value);
#else
    localtime_r(&value,&local);
#endif
    char buf[32]{};
    strftime(buf,sizeof(buf),seconds?"%Y-%m-%d %H:%M:%S":"%Y-%m-%d %H:%M",&local);
    return buf;
}
namespace dashboard {
inline string timerText(double ms){
    auto ds=int64_t(ms/100);
    return format("{:02}:{:02}.{}",ds/600,ds/10%60,ds%10);
}
inline string durationText(double ms){
    if(ms<1)return "<1 ms";
    return ms<1000?format("{:.0f} ms",ms):format("{:.1f} s",ms/1000);
}
inline string durationText(const J& entry){
    return entry.contains("compile_ms")?durationText(entry.at("compile_ms").get<double>()):"—";
}
inline string count(int n){
    auto out=to_string(n);
    for(int i=int(out.size())-3;i>0;i-=3)out.insert(size_t(i),",");
    return out;
}
inline Element splitLine(Color tint=stroke){
    return separatorCharacter("─")|color(tint)|xflex|ftxui::size(HEIGHT,EQUAL,1);
}
inline Element section(string title,Element end=nullptr){
    Elements items{line("── ",stroke),line(move(title))|bold,text(" "),splitLine()};
    if(end){items.push_back(text(" "));items.push_back(move(end));}
    return hbox(move(items));
}
inline Element padded(Element body,int margin){
    return hbox({text(string(margin,' ')),body|flex,text(string(margin,' '))});
}
inline Element welcome(PixelHost& host,const Overview& panel,int width,int udp,int http,bool live,bool roomy){
    const bool joined=panel.game==Overview::Recent,quiet=panel.game==Overview::Silent;
    bool art=width>=74;
    int left=art?max(width*47/100,37):width;
    auto port=[&](bool enabled,string name,int number,string state){
        const Color tint=enabled?sea:muted;
        return hbox({line(enabled?"■  ":"□  ",tint),line(move(name),tint),
            line("127.0.0.1:"+to_string(number),soft)|ftxui::size(WIDTH,EQUAL,18),line(move(state),tint)});
    };
    Elements words;
    auto title=joined?tr("Factorio 已连接","Factorio connected"):
        quiet?tr("连接状态未知","Connection unknown"):tr("等待 Factorio 连接","Waiting for Factorio");
    const auto tint=quiet?amber:sea;
    Element heading=hbox({line(">_ ",tint),line(title)|bold,line(" █",tint)});
    if(roomy)heading=heading|reflect(host.headline);
    words.push_back(heading);
    if(roomy)words.push_back(text(""));
    if(joined){
        words.push_back(line(clipped("Factorio "+clean(panel.gameVersion)+"  ·  "+clean(panel.connection),left),
                             panel.gameBuild==FCC_BUILD?soft:amber));
        words.push_back(line(tr("选择规划，点击「编译蓝图」。","Choose a plan and compile in FCC."),soft));
    }else if(quiet){
        words.push_back(line(string(tr("最近通信  ","Last contact  "))+when(panel.lastContactMs,true),soft));
        words.push_back(line(tr("暂停或空闲时会话仍保留。","Pausing or idling keeps the session."),soft));
    }else{
        words.push_back(hbox({line(tr("在游戏中按 ","Press "),soft),line("Ctrl+Shift+F",ice),
                              line(tr(" 打开 FCC。"," to open FCC."),soft)}));
        words.push_back(hbox({line(tr("导入 FP 规划，点击","Import a plan and select "),soft),
                              line(tr("「连接后端」。","Connect."))}));
    }
    words.push_back(text(""));
    words.push_back(port(true,"UDP   ",udp,tr("正在监听","Listening")));
    words.push_back(port(live,"HTTP  ",http,live?tr("已开启","Running"):tr("未开启","Off")));
    if(!panel.task.empty()){
        if(roomy)words.push_back(text(""));
        const bool bad=!panel.archiveError.empty();
        string msg=bad?string(tr("历史保存失败  ","History error  "))+clean(panel.archiveError):
            clean(panel.stage)+"  ·  "+clean(panel.title)+"  "+durationText(panel.elapsedMs);
        words.push_back(line(clipped(msg,left),bad?amber:soft));
    }
    Element summary=vbox(move(words))|vcenter;
    if(!art)return summary|flex;
    return hbox({summary|ftxui::size(WIDTH,EQUAL,left),text("  "),
                 vbox({text(""),graphics::picture(host,graphics::factory),text("")})|flex})|flex;
}
inline Element historyRow(const J* entry,int width,string stamp,Face face,bool selected,bool paddedRow){
    const bool small=width<75,compact=width<55;
    int sizeWidth=small?12:16,machines=small?7:11,timeWidth=small?8:12,date=small?13:19;
    int title=width-sizeWidth-timeWidth-(compact?0:machines+date)-1;
    auto fg=face.pressed?ink:selected?paper:soft;
    auto bg=face.pressed?sea:face.hot?hover:selected?slate:ink;
    auto col=[&](string label,int span){
        return hbox({filler(),line(clipped(label,span),entry?fg:muted)})|ftxui::size(WIDTH,EQUAL,span);
    };
    string name=entry?clean(str(entry->at("title"))):tr("规划名称","Plan");
    auto titleColor=face.pressed?ink:!entry?muted:selected?sea:paper;
    auto first=hbox({line(selected?" ›  ":"    ",face.pressed?ink:sea),line(clipped(name,title-4),titleColor)});
    Elements cells{first|ftxui::size(WIDTH,EQUAL,title)};
    cells.push_back(col(entry?entry->at("width").dump()+" × "+entry->at("height").dump():
        small?tr("尺寸","Size"):tr("尺寸（格）","Size (tiles)"),sizeWidth));
    if(!compact)cells.push_back(col(entry?entry->at("machines").dump():small?tr("机器","Units"):tr("机器数","Machines"),machines));
    cells.push_back(col(entry?durationText(*entry):tr("用时","Time"),timeWidth));
    if(!compact)cells.push_back(col(entry?move(stamp):tr("保存时间","Saved"),date));
    cells.push_back(text(" "));
    auto row=hbox(move(cells));
    if(entry&&paddedRow)row=vbox({row,text("")});
    return row|bgcolor(bg);
}

inline Element stages(LiveSearch::Phase phase,bool small){
    const string labels[]={small?tr("规划","Plan"):tr("读取规划","Read plan"),
        small?tr("搜索","Search"):tr("布局搜索","Layout search"),
        small?tr("复核","Review"):tr("物理复核","Physical review"),
        small?tr("蓝图","Blueprint"):tr("交付蓝图","Deliver blueprint")};
    Elements parts;
    for(int i=0;i<4;++i){
        if(i){parts.push_back(text(" "));parts.push_back(splitLine(i<=phase?slate:stroke));parts.push_back(text(" "));}
        parts.push_back(line((i<phase?"✓ ":i==phase?"› ":"◇ ")+labels[i],i<phase?sea:i==phase?amber:muted));
    }
    return hbox(move(parts));
}
inline Element searchPanel(PixelHost& host,const Overview& panel,int w,bool roomy){
    const auto& live=panel.live;
    const auto& stats=live.info;
    const auto trials=panel.attempts;
    const bool small=w<37;
    string workers=stats.workers?to_string(stats.workers)+tr(" 线程"," threads"):"";
    Elements rows{section(tr("搜索进度","Search"),line(workers,muted))};
    if(roomy)rows.push_back(text(""));
    string percent=stats.budget?format("{:.1f}%",100.*trials/stats.budget):"—";
    rows.push_back(hbox({line(small?tr("试排预算","Trials"):tr("已用试排预算","Trial budget"),soft),
        filler(),line(to_string(trials),sea),line(" / ",muted),
        line(stats.budget?to_string(stats.budget)+tr(" 次",""):"—")}));
    rows.push_back(hbox({graphics::budget(host,trials,stats.budget),line(" "+percent,sea)}));
    rows.push_back(hbox({line(small?tr("用时 ","Time "):tr("已用时间 ","Elapsed "),soft),
        line(timerText(panel.elapsedMs)),filler(),line(small?tr("可行 ","OK "):tr("可行方案 ","Feasible "),soft),
        line(to_string(live.feasible),ice)}));
    if(roomy)rows.push_back(splitLine());
    const auto& points=live.curve;
    Elements area{line(small?tr("最小占地","Min area"):tr("最小主体占地（格）","Min body area"),soft),filler()};
    area.push_back(line(points.empty()?"—":count(points.back().area)));
    if(points.size()>1){
        double gain=100.*(points.front().area-points.back().area)/points.front().area;
        area.push_back(line(format(" ↓ {:.1f}%",gain),sea));
    }
    rows.push_back(hbox(move(area)));
    if(points.empty())rows.push_back(line(tr("等待首个可行方案","Awaiting first layout"),muted)|center|flex);
    else{
        rows.push_back(graphics::trend(host,panel));
        rows.push_back(hbox({line(localizedFormat("第 {} 次","Trial {}",points.front().attempt),muted),
                             filler(),line(localizedFormat("{} 次","Trial {}",trials),muted)}));
    }
    return vbox(move(rows));
}
inline Element drawing(PixelHost& host,const LiveSearch& live,int w){
    auto& view=live.layout;
    auto dims=view?format("{} × {}",view->width,view->height)+tr(" 格"," tiles"):"";
    Element heading=section(w<40?tr("最小布局","Smallest"):tr("最小占地布局","Smallest layout"),line(dims,muted));
    if(!view){
        string label=live.phase==LiveSearch::Reading?tr("正在读取规划","Reading the plan"):
            live.phase==LiveSearch::Reviewing?tr("正在复核蓝图","Verifying the blueprint"):
            tr("通过物理检查后显示布局","Preview after physical checks");
        return vbox({heading,line(label,soft)|center|flex});
    }
    const bool full=w>=49;
    const string gap=full?"   ":" ";
    auto legend=hbox({line("■ ",sea),line(full?tr("生产机器","Machines"):tr("机器","Prod"),soft),
        line(gap+"■ ",amber),line(tr("物流","Routes"),soft),
        line(gap+"■ ",ice),line(full?tr("插件塔","Beacons"):tr("塔","BC"),soft),
        line(gap+"■ ",orchid),line(tr("成品","Output"),soft)});
    return vbox({heading,graphics::floorplan(host,view),legend|hcenter});
}
inline Element activity(const Overview& panel,int width,int limit){
    const auto& s=panel.live;
    Elements events;
    auto add=[&](double ms,Color color,string kind,string text,bool cursor=false){
        int label=width<68?10:13;
        events.push_back(hbox({line(timerText(ms)+"  ",muted),line(clipped(kind,label-1),color)|ftxui::size(WIDTH,EQUAL,label),
             line(clipped(text,width-label-12),soft),line(cursor?" ▌":"",color)}));
    };
    if(s.curve.size()<2)add(0,ice,s.verify?tr("开始复核","Verify"):tr("读取规划","Read plan"),clean(panel.title));
    if(s.curve.empty()&&s.info.budget)
        add(s.searchStartMs,sea,tr("试排预算","Budget"),localizedFormat("{} 次试排，{} 线程","{} trials, {} threads",s.info.budget,s.info.workers));
    auto milestone=[&](const LiveSearch::Minimum& p,bool first){
        add(p.ms,first?ice:sea,first?tr("首个方案","First fit"):tr("占地减小","Smaller fit"),
            localizedFormat("第 {} 次试排，主体占地 {} 格","Trial {} · {} tiles",p.attempt,count(p.area)));
    };
    for(size_t i=s.curve.size()>2?s.curve.size()-2:0;i<s.curve.size();++i)
        milestone(s.curve[i],i==0);
    const string labels[]={tr("读取规划","Reading"),tr("正在搜索","Searching"),tr("物理复核","Reviewing"),tr("交付蓝图","Delivering")};
    const string detail[]={tr("检查设备与生产要求","Checking equipment and targets"),tr("联合布局、布线与供电","Optimizing layout, routes and power"),
        tr("检查整厂布局和交付能力","Checking layout and delivery"),tr("整理蓝图与编译结果","Preparing the result")};
    add(panel.elapsedMs,amber,panel.cancelling?tr("正在停止","Stopping"):labels[s.phase],
        panel.cancelling?tr("等待当前工作结束","Finishing active work"):detail[s.phase],true);
    int n=min(limit,int(events.size()));
    Elements rows{section(tr("编译记录","Activity"),line(localizedFormat("最近 {} 条","Last {}",n),muted))};
    for(int i=int(events.size())-n;i<int(events.size());++i)rows.push_back(events[i]);
    return vbox(move(rows));
}
inline Element running(PixelHost& host,const Overview& panel,int width,int height){
    const auto& s=panel.live;
    bool wide=width>=80,roomy=height>=26;
    string from=panel.source=="HTTP"?tr("本地网页","Local web"):
        panel.game==Overview::Recent?tr("Factorio 已连接","Factorio connected"):
        panel.game==Overview::Silent?tr("连接状态未知","Connection unknown"):tr("游戏已断开","Disconnected");
    string details;
    if(s.info.steps){
        if(wide)details=string(s.info.fixed?tr("固定机器与插件","Fixed machines & modules"):
                                      tr("按交付量重算","Delivery target"))+" · ";
        int n=s.layout?s.layout->machines:s.info.machines;
        details+=localizedFormat("{} 道工序 · {} 台机器","{} steps · {} machines",s.info.steps,n);
    }
    const int space=max(6,width-string_width(details)-string_width(from)-7);
    const auto state=panel.source=="HTTP"?ice:panel.game==Overview::Recent?sea:amber;
    Elements content;
    if(roomy)content.push_back(text(""));
    int cell=roomy?host.headingCell():host.cell;
    const string title=clipped(clean(panel.title),space*host.cell/cell);
    Element heading=line(title)|bold;
    if(roomy)heading=heading|reflect(host.headline)|ftxui::size(WIDTH,EQUAL,(string_width(title)*cell+host.cell-1)/host.cell);
    content.push_back(hbox({heading,line("   "+details,soft)|xflex_shrink,
                            filler(),line("■ "+from,state)}));
    if(roomy)content.push_back(text(""));
    if(!s.verify)content.push_back(stages(s.phase,!wide));
    if(height>=23)content.push_back(text(""));
    if(s.verify){
        content.push_back(vbox({line(tr("正在复核已生成的蓝图","Verifying an existing blueprint"),ice),
                                line(timerText(panel.elapsedMs),soft)})|center|flex);
    }else{
        const int gap=wide?4:2,left=(width-gap)*44/100;
        content.push_back(hbox({searchPanel(host,panel,left,roomy)|ftxui::size(WIDTH,EQUAL,left),
            text(string(gap,' ')),drawing(host,s,width-left-gap)|flex})|flex);
    }
    if(height>=23)content.push_back(text(""));
    if(height>=20)content.push_back(activity(panel,width,height<23?2:3));
    if(roomy)content.push_back(text(""));
    return vbox(move(content))|flex;
}
} // namespace dashboard
} // namespace fcc::tui
