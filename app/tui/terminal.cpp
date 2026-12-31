#include "service.hpp"
#include "service/history.hpp"
#include "service/updates.hpp"
#include "theme.hpp"
#include "pixel.hpp"
#include "dashboard.hpp"
#include <ftxui/component/loop.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/node.hpp>
#include <ftxui/screen/terminal.hpp>
#include <ctime>
#include <iostream>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace fcc {
namespace tui {
namespace {
// The page is already laid out in terminal cells. Print its actual rows,
// skipping vertical whitespace so a tall window doesn't stall the animation.
class PagePrint final:public ftxui::Node {
    int elapsed,headerRows;
public:
    PagePrint(int ms,int header):elapsed(ms-printStartMs),headerRows(header){}
    void Render(Screen& screen)override{
        screen.SetCursor({0,0,Screen::Cursor::Hidden});
        const int width=screen.dimx(),height=screen.dimy();
        struct Span {int first,end;};
        vector<Span> lines(height,{width,0});
        int bodyLines=0;
        for(int y=0;y<height;++y){
            auto& span=lines[y];
            for(int x=0;x<width;++x){
                const auto& ch=screen.PixelAt(x,y).character;
                if(ch.empty()||ch==" ")continue;
                span.first=min(span.first,x);
                span.end=x+1;
            }
            if(span.end&&y>=headerRows)++bodyLines;
        }
        // Print the menu while the mark rises. The body starts only once
        // the mark is above it, independent of locale and window height.
        double remaining=double(elapsed-liftMs)*bodyLines/(travelMs-liftMs);
        for(int y=0;y<height;++y){
            const auto [first,end]=lines[y];
            const bool header=y<headerRows;
            const double progress=header?double(elapsed)/liftMs:remaining;
            if(end&&!header)--remaining;
            if(progress>=1||(!end&&progress>=0))continue;
            const bool printing=end&&progress>=0;
            int cut=0;
            if(printing){
                cut=first+int((end-first)*progress);
                // The second cell of a wide glyph belongs to the first.
                if(cut>0&&string_width(screen.PixelAt(cut-1,y).character)>1)++cut;
            }
            for(int x=cut;x<width;++x){
                auto& p=screen.PixelAt(x,y);
                auto bg=printing?p.background_color:ink;
                p=Pixel{};
                p.background_color=bg;
                if(printing&&x==cut){
                    p.character="▄";
                    p.foreground_color=sea;
                }
            }
        }
    }
};

string savedAt(const J& entry){
    auto stamp=when(entry.at("created_ms").get<int64_t>());
    auto now=time(nullptr);
    tm local{};
#ifdef _WIN32
    localtime_s(&local,&now);
#else
    localtime_r(&now,&local);
#endif
    char day[16]{};
    strftime(day,sizeof(day),"%Y-%m-%d",&local);
    if(stamp.starts_with(day))return string(tr("今天 ","Today "))+stamp.substr(11);
    --local.tm_mday;local.tm_isdst=-1;mktime(&local);
    strftime(day,sizeof(day),"%Y-%m-%d",&local);
    if(stamp.starts_with(day))return string(tr("昨天 ","Yest. "))+stamp.substr(11);
    return stamp.substr(5);
}
string lower(string str){
    for(auto& c:str)if(c>='A'&&c<='Z')c+=32;
    return str;
}
string utf8(const fs::path& path){
    auto bytes=path.u8string();
    return clean(string(bytes.begin(),bytes.end()));
}
struct Layout {
    static constexpr int maxRecent=3;
    int width=0,height=0,margin=2;
    bool roomy=false;
    void resize(Dimensions screen){
        height=screen.dimy;
        margin=screen.dimx>=84?3:screen.dimx>=58?2:1;
        width=max(1,screen.dimx-2*margin);
        roomy=height>=26;
    }
};
string origin(const J& entry){
    return entry.at("source")=="game"?tr("游戏","Game"):tr("网页","Web");
}
// Nested FTXUI containers normally wrap Tab inside the innermost group.
// Traverse the active page once, skipping controls hidden by Maybe().
void collectControls(const Component& node,Components& order){
    if(!node||!node->Focusable())return;
    if(!node->ChildCount())order.push_back(node);
    for(size_t i=0;i<node->ChildCount();++i)collectControls(node->ChildAt(i),order);
}
struct Library {
    J index=J::array();
    string query;
    vector<string> labels,ids;
    size_t skipped=0;
    int selected=0;
    void filter(){
        auto word=lower(query);
        labels.clear();ids.clear();selected=0;
        for(auto& x:index){
            auto title=clean(str(x.at("title")));
            string stamp=when(x.at("created_ms").get<int64_t>());
            auto search=lower(title+" "+x.at("products").dump()+" "+stamp+" "+str(x.at("version")));
            if(search.find(word)==string::npos)continue;
            labels.push_back(stamp+"   "+origin(x)+"   "+x.at("width").dump()+"×"+x.at("height").dump()+"   "+title);
            ids.push_back(str(x.at("id")));
        }
    }
    void refresh(const fs::path& root){
        string current=selected>=0&&size_t(selected)<ids.size()?ids[selected]:"";
        auto data=historyIndex(root);
        skipped=data.at("skipped").get<size_t>();
        index=move(data.at("entries"));
        filter();
        if(auto i=ranges::find(ids,current);i!=ids.end())selected=int(i-ids.begin());
    }
};
}
} // namespace tui

void runTerminal(Jobs& jobs,const ServerOptions& opts,const TerminalWeb& web,const atomic_bool& ending){
    using namespace tui;
    using namespace ftxui;
    auto screen=ScreenInteractive::Fullscreen();
    screen.TrackMouse(true);
    screen.ForceHandleCtrlC(false);
    PixelHost pixel;
    pixel.pixelFont=opts.pixel;
#ifdef _WIN32
    // The Windows VT host supports RGB even without TERM/COLORTERM.
    // In a 16-colour palette hover and the resting rail both become black.
    Terminal::SetColorSupport(Terminal::TrueColor);
#else
    if(opts.window)Terminal::SetColorSupport(Terminal::TrueColor);
#endif
    auto dimensions=[&]{return opts.window?pixel.size:Terminal::Size();};
    auto leave=[&]{if(opts.window)pixel.closed=true;else screen.Exit();};
    Overview panel=jobs.overview();
    Preferences settings=opts.settings, draft=settings;
    setPalette(settings.theme);
    Updates releases;
    bool displayUpdates=settings.autoUpdates;
    if(displayUpdates)try{releases.start(false);}catch(const exception&){}
    Layout ui;
    ui.resize(dimensions());
    atomic_bool animating{settings.animation};
    optional<Clock::time_point> started;
    auto preview=[&]{started.reset();animating=true;};
    Library lib;
    int tab=0;
    string status,confirm,stopTask,udp=to_string(settings.udp),http=to_string(settings.http);
    string langLabel,logLabel,themeLabel;
    optional<J> detail;
    int recent=0;
    function<void()> pendingSave;
    bool failed=false;
    auto show=[&](string s,bool error=false){status=clean(move(s));failed=error;};
    auto attempt=[&](auto fn){
        try{fn();}catch(const exception& e){show(e.what(),true);}
    };
    bool indexLoaded=false;
    auto refresh=[&]{
        indexLoaded=true;
        attempt([&]{lib.refresh(jobs.historyFolder());});
    };
    auto select=[&](int page){
        tab=page;
        setPalette(tab==2?draft.theme:settings.theme);
        show({});
        if(tab==1)refresh();
    };
    auto browse=[&](string route){
        attempt([&]{
            web.open(settings.http,route,web.running()||!route.empty()||settings.openBrowser);
            show("http://127.0.0.1:"+to_string(settings.http)+"/"+route);
        });
    };
    auto openEntry=[&]{
        if(lib.selected<0||size_t(lib.selected)>=lib.ids.size())show(tr("请先选择历史蓝图","Select a saved blueprint"),true);
        else browse("#history/"+lib.ids[lib.selected]);
    };
    auto quit=[&]{
        detail.reset();pendingSave={};
        if(jobs.overview().running)confirm=tr("正在编译，退出将停止当前任务。继续退出？","A job is running. Stop it and quit?");
        else leave();
        stopTask.clear();
    };
    auto halt=[&]{
        if(!panel.running)return;
        stopTask=panel.task;
        confirm=tr("停止当前任务？之前保存的蓝图会保留。","Stop this job? Saved blueprints will be kept.");
    };
    auto confirmAction=[&]{
        if(pendingSave){
            auto save=exchange(pendingSave,nullptr);
            confirm.clear();
            attempt(save);
            return;
        }
        if(stopTask.empty())leave();
        else if(!jobs.cancel(stopTask))show(tr("这个任务已经结束","This job already finished"));
        stopTask.clear();confirm.clear();
    };
    auto dismiss=[&]{stopTask.clear();confirm.clear();pendingSave={};detail.reset();};
    auto modal=[&]{return !confirm.empty()||detail.has_value();};
    auto yes=button(tr("确认","Confirm"),confirmAction,amber),no=button(tr("返回","Go back"),dismiss);
    auto question=Container::Horizontal({no,yes});
    auto recentCount=[&]{return panel.running?0:min(Layout::maxRecent,int(lib.index.size()));};
    auto details=[&]{
        if(recent>=0&&recent<recentCount())detail=lib.index.at(recent);
    };
    auto more=button(tr("打开蓝图与生产图","Open diagrams"),[&]{
        string id=str(detail->at("id"));
        dismiss();
        browse("#history/"+id);
    },sea);
    auto back=button(tr("返回","Back"),dismiss);
    auto detailActions=Container::Horizontal({back,more});
    auto detailView=[&]{
        const auto& e=*detail;
        auto rows=vbox({
            line(clipped(clean(str(e.at("title"))),min(46,ui.width-6)),sea)|bold,
            dashboard::splitLine(),
            field(tr("蓝图尺寸","Size"),e.at("width").dump()+" × "+e.at("height").dump()),
            field(tr("工序数","Steps"),e.at("steps").dump()),
            field(tr("生产机器","Machines"),e.at("machines").dump()),
            field(tr("编译用时","Compile time"),dashboard::durationText(e)),
            field(tr("保存时间","Saved"),when(e.at("created_ms").get<int64_t>())),
            field(tr("构建版本","Build"),clean(str(e.at("version"))),ice),
            text(""),hbox({back->Render(),filler(),more->Render()})});
        return dashboard::padded(vbox({text(""),rows,text("")}),2)|ftxui::size(WIDTH,EQUAL,min(52,ui.width))|
            ftxui::size(HEIGHT,EQUAL,12)|bgcolor(rail)|borderStyled(LIGHT,stroke)|center|flex;
    };
    auto keyButton=[&](string key,function<string()> label,function<void()> fn){
        return Make<Action>([&,key=move(key),label=move(label)](Face f){
            auto result=hbox({line(" "+key+" ",f.pressed?ink:key=="■"?danger:ice),
                              line(label()+" ",f.foreground(soft))});
            return result|bgcolor(f.background(rail));
        },move(fn));
    };
    auto www=keyButton("W",[&]{
        return string(web.running()?tr("打开网页","Open web"):tr("开启网页","Start web"));
    },[&]{browse("");});
    auto off=keyButton("■",[]{return tr("关闭 HTTP","Stop HTTP");},[&]{
        web.stop();
        show(tr("HTTP 已关闭，游戏服务仍在运行","HTTP stopped. Game service is running."));
    });
    auto openHist=keyButton("2",[]{return tr("蓝图历史","History");},[&]{select(1);});
    auto diag=keyButton("4",[]{return tr("诊断","Logs");},[&]{select(3);});
    auto cancel=keyButton("■",[]{return tr("停止编译","Stop job");},halt);
    auto exitButton=keyButton("Ctrl+C",[]{return tr("退出","Quit");},quit);
    auto helpButton=keyButton("F1",[]{return tr("帮助","Help");},[&]{select(4);});
    auto moveRecent=[&](int step){
        const int n=recentCount();
        if(n)recent=(recent+step+n)%n;
    };
    auto next=keyButton("↑↓",[]{return tr("选择蓝图","Select");},[&]{moveRecent(1);});
    auto inspect=keyButton("Enter",[]{return tr("查看详情","Details");},details);
    auto hasHttp=[&]{return web.running();};
    auto busy=[&]{return panel.running&&!panel.cancelling;};
    auto waiting=[&]{return !panel.running;};
    auto navigationRoom=[&]{return ui.width>=(hasHttp()?72:61)+(waiting()?5:0);};
    auto shortcuts=Container::Horizontal({
        www,Maybe(off,hasHttp),
        Maybe(next,[&]{return recentCount()>0&&navigationRoom();}),
        Maybe(inspect,[&]{return recentCount()>0;}),
        Maybe(openHist,[&]{return panel.running||!recentCount();}),
        Maybe(diag,[&]{return panel.running&&navigationRoom();})});
    auto commands=Container::Horizontal({
        Maybe(helpButton,[&]{return waiting()&&(navigationRoom()||!hasHttp());}),
        Maybe(cancel,busy),Maybe(exitButton,waiting)});
    auto gameMod=[&]()->string_view{return panel.game==Overview::Waiting?string_view{}:string_view(panel.gameBuild);};
    auto backendUpdate=[&]{return releases.visible();};
    auto modUpdate=[&]{return releases.modVisible(gameMod());};
    auto hasRelease=[&]{return displayUpdates&&!panel.running&&(backendUpdate()||modUpdate());};
    auto canDownload=[&]{return backendUpdate()&&releases.available().package;};
    auto notes=button(tr("更新说明","Release notes"),[&]{openBrowser(releases.available().url(false));},ice);
    auto download=button(tr("下载新版","Download"),[&]{openBrowser(releases.available().url(true));},sea);
    auto modPage=button(tr("模组站","Mod Portal"),[]{openBrowser("https://mods.factorio.com/mod/factorycc");},sea);
    auto skipVersion=button(tr("忽略本次更新","Skip updates"),[&]{attempt([&]{releases.ignore(gameMod());www->TakeFocus();});});
    auto releaseActions=Maybe(Container::Horizontal({Maybe(notes,backendUpdate),Maybe(download,canDownload),
                                                    Maybe(modPage,modUpdate),skipVersion}),hasRelease);
    auto all=Make<Action>([&](Face f){
        return hbox({line(" 2 ",f.pressed?ink:ice),line(tr("查看全部 ›","View all ›"),f.foreground(soft))})|
               bgcolor(f.background(ink));
    },[&]{select(1);});
    Components links,recordActions;
    for(int i=0;i<Layout::maxRecent;++i){
        auto link=Make<Action>([&,i](Face f){
            const auto& entry=lib.index.at(i);
            return dashboard::historyRow(&entry,ui.width,savedAt(entry),f,i==recent,ui.roomy&&!hasRelease());
        },[&,i]{recent=i;details();});
        recordActions.push_back(link);
        links.push_back(Maybe(link,[&,i]{return i<recentCount();}));
    }
    auto recentLinks=Container::Vertical(links);
    auto home=Renderer(Container::Vertical({releaseActions,Maybe(all,waiting),recentLinks,Container::Horizontal({shortcuts,commands})}),[&]{
        recent=clamp(recent,0,max(0,recentCount()-1));
        for(int i=0;i<recentCount();++i)if(recordActions[i]->Focused())recent=i;
        Elements rows;
        if(panel.running){
            rows.push_back(dashboard::running(pixel,panel,ui.width,ui.height));
        }else{
            if(hasRelease()){
                Elements choices,notice;
                if(backendUpdate()){
                    notice.push_back(line(string(tr("  ↑ 后端更新  ","  ↑ Backend update  "))+FCC_VERSION+" → "+releases.available().version,ice)|bold);
                    choices.push_back(notes->Render());
                }
                if(canDownload())choices.push_back(download->Render());
                if(modUpdate()){
                    notice.push_back(line("  ↑ Mod  "+releases.modStatus(gameMod()),sea)|bold);
                    choices.push_back(modPage->Render());
                }
                choices.push_back(skipVersion->Render());
                notice.push_back(hbox(move(choices)));
                rows.push_back(vbox(move(notice))|borderStyled(ROUNDED,stroke));
            }
            rows.push_back(dashboard::welcome(pixel,panel,ui.width,opts.udpPort,settings.http,hasHttp(),ui.roomy&&!hasRelease()));
            rows.push_back(dashboard::section(tr("最近蓝图","Recent blueprints"),all->Render()));
            if(recentCount()){
                if(ui.height>=29&&!hasRelease())rows.push_back(text(""));
                rows.push_back(dashboard::historyRow(nullptr,ui.width,{},Face{},false,false));
                Elements entries;
                for(int i=0;i<recentCount();++i)entries.push_back(links[i]->Render());
                pixel.selectedRecord=recent;
                auto block=vbox(move(entries));
                if(ui.roomy&&!hasRelease())block=block|reflect(pixel.recent);
                rows.push_back(block);
            }else{
                const char* message=settings.archive?tr("尚无蓝图。通过验收后，新蓝图会显示在这里。",
                    "No blueprints yet. Accepted compilations will appear here."):
                    tr("自动保存已关闭。可在设置中开启蓝图历史。","Auto-save is off. Enable it in Settings.");
                rows.push_back(line(clipped(message,ui.width),muted)|center|ftxui::size(HEIGHT,EQUAL,ui.roomy?5:3));
            }
            if(ui.roomy)rows.push_back(text(""));
        }
        if(!status.empty()&&(!panel.running||failed))rows.push_back(line(clipped(status,ui.width),failed?amber:soft));
        auto strip=dashboard::padded(hbox({shortcuts->Render(),filler(),commands->Render()}),max(0,ui.margin-1));
        if(ui.roomy)strip=vbox({text(""),strip,text("")});
        return vbox({dashboard::padded(vbox(move(rows)),ui.margin)|flex,strip|bgcolor(rail)})|flex;
    });

    InputOption searchOpt;
    searchOpt.multiline=false;
    searchOpt.on_change=[&]{lib.filter();};
    auto search=Input(&lib.query,tr("名称、产物、日期或版本","Name, product, date or version"),searchOpt);
    auto listing=MenuOption::Vertical();
    listing.on_enter=openEntry;
    listing.entries_option.transform=[](EntryState e){
        return hbox({line(e.active?" › ":"   "),line(e.label,e.active?sea:paper)|xflex,filler()})|
               bgcolor(e.active?slate:ink);
    };
    auto records=Menu(&lib.labels,&lib.selected,listing);
    auto open=button(tr("查看蓝图与生产图","View both diagrams"),openEntry,sea);
    auto reload=button(tr("刷新","Refresh"),refresh);
    auto library=Renderer(Container::Vertical({search,Maybe(records,[&]{return !lib.ids.empty();}),Container::Horizontal({open,reload})}),[&]{
        Elements list{prompt(tr("蓝图历史","Blueprint history"))};
        if(ui.roomy)list.push_back(text(""));
        list.push_back(hbox({line(tr(" 搜索  "," Find  "),ice),search->Render()|flex,
                             line("  "+to_string(lib.ids.size())+" / "+to_string(lib.index.size())+" ",soft)})|bgcolor(slate));
        list.push_back(text(""));
        if(lib.ids.empty()){
            Elements empty{line(lib.index.empty()?tr("此目录下暂无蓝图","No blueprints in this folder"):
                            tr("没有匹配的记录","No matching records"),soft)};
            if(lib.index.empty()&&opts.historyOverride.empty())
                empty.push_back(line(tr("旧记录可在设置中指定原 FCC-history 目录。",
                    "Select the old FCC-history folder in Settings."),muted));
            list.push_back(vbox(move(empty))|center|flex);
        }else list.push_back(records->Render()|vscroll_indicator|yframe|flex);
        if(lib.skipped)list.push_back(line(to_string(lib.skipped)+tr(" 条损坏的索引已跳过"," unreadable entries skipped"),amber));
        list.push_back(rule());
        list.push_back(line(clipped(utf8(jobs.historyFolder()),ui.width),soft));
        list.push_back(commandBar({open->Render(),reload->Render(),filler()},ui.roomy));
        return vbox(move(list))|flex;
    });

    InputOption singleLine;
    singleLine.multiline=false;
    string limit=to_string(settings.historyLimit),idle=to_string(settings.idleMinutes);
    string trials=to_string(settings.autoTrialLimit),events=to_string(settings.eventLimit);
    auto trialField=Input(&trials,"0",singleLine),eventField=Input(&events,"0",singleLine);
    auto udpField=Input(&udp,"18433",singleLine),httpField=Input(&http,"18432",singleLine);
    auto historyField=Input(&draft.historyDir,tr("留空使用个人数据目录下的 FCC-history","Blank uses your FactoryCC data folder"),singleLine);
    auto limitField=Input(&limit,"0",singleLine),idleField=Input(&idle,"0",singleLine);
    auto archive=toggle(tr("自动保存验收通过的蓝图","Save accepted blueprints"),&draft.archive);
    auto animation=toggle(tr("启动时播放字符流动画","Play startup animation"),&draft.animation);
    auto launchWeb=toggle(tr("开启 HTTP 时自动打开浏览器","Open browser when HTTP starts"),&draft.openBrowser);
    auto notify=toggle(tr("编译完成时发送桌面通知","Notify when compilation finishes"),&draft.notifications);
    auto fontFiles=button(tr("导出字体","Export font"),[&]{
        attempt([&]{
            const auto dir=appDirectory()/"Fusion-Pixel-12";
            exportFont(dir);
            show(tr("字体已导出到 ","Font exported to ")+utf8(dir));
        });
    },ice);
    Components fontActions;
#ifdef _WIN32
    auto pixelMode=toggle(tr("启动时使用像素字体","Pixel font on startup"),&draft.pixelWindow);
    fontActions.push_back(pixelMode);
#endif
    fontActions.push_back(fontFiles);
    auto automatic=toggle(tr("每日检查更新","Check daily"),&draft.autoUpdates);
    string checkLabel;
    auto checkNow=button(&checkLabel,[&]{
        attempt([&]{
            if(releases.start(true)){displayUpdates=true;show(tr("正在检查后端和 Mod 更新…","Checking for backend and mod updates…"));}
        });
    },ice);
    auto replay=button(tr("预览启动画面","Preview intro"),preview,ice);
    auto lang=button(&langLabel,[&]{draft.locale=draft.locale=="auto"?"zh":draft.locale=="zh"?"en":"auto";});
    auto level=button(&logLabel,[&]{
        draft.logLevel=draft.logLevel=="normal"?"verbose":draft.logLevel=="verbose"?"errors":"normal";
    });
    auto palette=button(&themeLabel,[&]{
        draft.theme=draft.theme=="classic"?"amber":draft.theme=="amber"?"green":"classic";
        setPalette(draft.theme);
    });
    auto apply=[&]{
        savePreferences(draft);
        jobs.configure(draft);
        bool restart=settings.udp!=draft.udp||settings.locale!=draft.locale||settings.pixelWindow!=draft.pixelWindow;
        if(settings.autoUpdates!=draft.autoUpdates){
            displayUpdates=draft.autoUpdates;
            if(displayUpdates)try{releases.start(false);}catch(const exception&){}
        }
        settings=draft;
        setPalette(settings.theme);
        lib=Library{};
        indexLoaded=false;
        show(restart?tr("设置已保存，请重启后端以应用更改。","Settings saved. Restart the backend to apply changes."):
                     tr("设置已保存。","Settings saved."));
        refresh();
    };
    auto save=button(tr("保存设置","Save settings"),[&]{
        attempt([&]{
            draft.udp=portNumber(udp);
            draft.http=portNumber(http);
            draft.historyLimit=nonnegativeNumber(limit);
            draft.idleMinutes=nonnegativeNumber(idle);
            draft.autoTrialLimit=nonnegativeNumber(trials);
            draft.eventLimit=nonnegativeNumber(events);
            ensure(!web.running()||settings.http==draft.http,tr("请先在总览关闭 HTTP 再改网页端口","Stop HTTP in Overview before changing the web port"));
            if(!draft.historyDir.empty()){
                auto dir=historyPath(draft,{});
                error_code ec;
                bool exists=fs::exists(dir,ec);
                ensure(!ec&&(!exists||fs::is_directory(dir,ec)),tr("历史目录不可用，请填写文件夹路径。","Choose a valid folder for blueprint history."));
                draft.historyDir=utf8(dir);
            }
            bool stricter=draft.historyLimit>0&&draft.archive&&
                (!settings.archive||settings.historyLimit==0||draft.historyLimit<settings.historyLimit||draft.historyDir!=settings.historyDir);
            if(stricter){
                confirm=localizedFormat("从下次成功保存起，只保留最近 {} 条蓝图，自动删除更早的完整记录。继续吗？",
                    "Starting with the next successful save, keep the newest {} blueprints and delete older complete records. Continue?",draft.historyLimit);
                pendingSave=apply;
                no->TakeFocus();
            }else apply();
        });
    },sea);
    auto reset=button(tr("撤销更改","Undo changes"),[&]{
        draft=settings;udp=to_string(draft.udp);http=to_string(draft.http);
        limit=to_string(draft.historyLimit);idle=to_string(draft.idleMinutes);
        trials=to_string(draft.autoTrialLimit);events=to_string(draft.eventLimit);
        setPalette(settings.theme);
        show({});
    });
    auto settingsList=Container::Vertical({udpField,httpField,idleField,launchWeb,notify,lang,palette,level,
        animation,Container::Horizontal(fontActions),Container::Horizontal({automatic,checkNow}),trialField,eventField,archive,historyField,limitField});
    auto prefs=Renderer(Container::Vertical({settingsList,Container::Horizontal({save,reset,replay})}),[&]{
        checkLabel=releases.active()?tr("检查中…","Checking…"):tr("检查更新","Check now");
        langLabel=draft.locale=="auto"?tr("跟随系统","System"):draft.locale=="zh"?"中文":"English";
        logLabel=draft.logLevel=="normal"?tr("普通","Normal"):draft.logLevel=="errors"?tr("仅错误","Errors only"):tr("详细","Verbose");
        themeLabel=draft.theme=="classic"?tr("经典","Classic"):draft.theme=="amber"?tr("琥珀","Amber"):tr("荧光绿","Green");
        const bool wide=ui.width>=92;
        auto setting=[](string title,Component input,int columns=15,string help=""){
            return hbox({line("  "+title)|ftxui::size(WIDTH,EQUAL,20),
                input->Render()|ftxui::size(WIDTH,EQUAL,columns)|bgcolor(dock),line(" "+help,muted)});
        };
        Elements service{line(tr("本机服务","Local services"),ice)|bold,
            setting(tr("后端 UDP 端口","Backend UDP port"),udpField,9),
            setting(tr("网页 HTTP 端口","Web HTTP port"),httpField,9),
            setting(tr("空闲退出","Idle exit"),idleField,6,tr("分钟，0 关闭","min, 0 off")),
            launchWeb->Render(),notify->Render()};
        Elements appearance{line(tr("终端","Terminal"),ice)|bold,
            setting(tr("界面语言","Language"),lang),setting(tr("配色主题","Color theme"),palette),
            setting(tr("日志级别","Log level"),level),animation->Render()};
        Elements fontRow;
        for(auto& action:fontActions)fontRow.push_back(action->Render());
        appearance.push_back(hbox(move(fontRow)));
        Elements rows;
        if(wide){
            rows.push_back(hbox({vbox(move(service))|xflex,rule(),text("  "),vbox(move(appearance))|xflex}));
            rows.push_back(text(""));
            if(ui.roomy){
                rows.push_back(line(tr("  后端 UDP 应与模组设置相同，与游戏启动参数中的端口不同。",
                                       "  Match FCC's mod setting for backend UDP. Factorio's launch port must differ."),soft));
                rows.push_back(text(""));
            }
        }else{
            rows.push_back(vbox(move(service)));
            rows.push_back(vbox(move(appearance)));
        }
        auto stamp=releases.lastCheck();
        auto checked=line(string(tr("  上次检查  ","  Last check  "))+(stamp?when(stamp*1000):"—"),soft);
        auto actions=hbox({automatic->Render(),checkNow->Render()});
        rows.push_back(wide?hbox({actions,checked}):vbox({actions,checked}));
        rows.push_back(field(tr("后端更新","Backend updates"),releases.backendStatus(),backendUpdate()?ice:soft));
        rows.push_back(field(tr("游戏 Mod","Game mod"),releases.modStatus(gameMod()),modUpdate()?sea:soft));
        rows.push_back(line(tr("计算预算 · 0 为自动，下次任务生效","Compute limits · 0 for auto, applies to new jobs"),ice)|bold);
        rows.push_back(setting(tr("自动试排上限","Auto trial cap"),trialField,10,tr("次，至少 8，手动搜索不受限","min 8, excludes manual search")));
        rows.push_back(setting(tr("事件上限","Event cap"),eventField,10,tr("每次模拟，备选方案共享一份","per simulation, shared by challengers")));
        rows.push_back(line(tr("蓝图历史","Blueprint history"),ice)|bold);
        rows.push_back(archive->Render());
        rows.push_back(hbox({line(tr("  保存目录          ","  Folder            ")),historyField->Render()|flex|bgcolor(dock)}));
        rows.push_back(setting(tr("保留数量","Keep newest"),limitField,6,tr("条，0 不限","entries, 0 unlimited")));
        if(!opts.historyOverride.empty())
            rows.push_back(line(tr("  本次使用 --history-dir 指定的目录。","  --history-dir overrides the folder for this run."),amber));
        else if(ui.roomy)
            rows.push_back(line(tr("  设置上限后，新蓝图成功保存时会清理超出的旧记录。","  With a limit, successful saves remove older entries beyond that limit."),soft));
        return vbox({vbox(move(rows))|yframe|flex,
            commandBar({save->Render(),reset->Render(),filler(),replay->Render()},ui.roomy)})|flex;
    });

    auto diagnostics=Renderer([&]{
        Elements rows{prompt(tr("连接诊断","Diagnostics")),text(""),field(tr("后端构建","Backend build"),FCC_BUILD,ice),
            field(tr("游戏 Mod 构建","Game Mod build"),panel.gameBuild.empty()?"—":clean(panel.gameBuild)),
            field(tr("接口版本","API versions"),string(tr("后端 ","Backend "))+to_string(FCC_API)+"    Mod "+(panel.gameApi?to_string(panel.gameApi):"—"),
                  panel.gameApi&&panel.gameApi!=FCC_API?amber:sea),
            field(tr("后端监听","Backend UDP"),"127.0.0.1:"+to_string(opts.udpPort),sea),
            field(tr("游戏来源端口","Last game UDP"),panel.gamePort?to_string(panel.gamePort):"—"),
            field(tr("最近握手","Game handshake"),panel.connection.empty()?tr("未收到握手","No handshake yet"):panel.connection),
            field(tr("最近通信","Last contact"),panel.lastContactMs?when(panel.lastContactMs,true):"—",
                  panel.game==Overview::Silent?amber:soft),
            rule(),line(tr("本次运行记录","Recent activity"),amber)};
        const auto count=size_t(max(1,ui.height-17));
        for(size_t i=panel.messages.size()>count?panel.messages.size()-count:0;i<panel.messages.size();++i)
            rows.push_back(line("  ›  "+clean(panel.messages[i])));
        if(panel.messages.empty())rows.push_back(line(tr("  还没有连接或任务记录。","  No connections or jobs yet."),soft));
        if(!panel.archiveError.empty())rows.push_back(line(clean(panel.archiveError),amber));
        rows.push_back(filler());
        rows.push_back(line(clipped(utf8(appDirectory()/"logs"),ui.width),soft));
        return vbox(move(rows))|flex;
    });
    auto help=Renderer([&]{
        return vbox({prompt(tr("使用帮助","Help")),text(""),line(tr("01   首次使用","01   First use"),sea)|bold,
            line(tr("在 Steam 启动选项添加下方参数，重启游戏。","Add to Steam launch options, then restart Factorio.")),
            line("     --enable-lua-udp 18434",amber),text(""),
            line(tr("02   连接游戏","02   Connect in game"),sea)|bold,
            line(tr("按 Ctrl+Shift+F 导入 FP 规划，点击「连接后端」。","Press Ctrl+Shift+F, import a plan and connect.")),
            line(string(tr("游戏模组设置中的后端端口应为 ","Match the backend port in Mod settings to "))+to_string(opts.udpPort),ice),
            text(""),line(tr("03   历史蓝图","03   Saved blueprints"),sea)|bold,
            line(tr("选择一条记录，在本地网页对照生产图和实体布局。","Select a record to view both diagrams in a browser.")),
            line(tr("可在设置中预览或关闭开场动画。","Preview or disable the intro in Settings."),soft),
            filler()})|flex;
    });
    vector<string> titles={tr("总览","Overview"),tr("蓝图历史","History"),tr("设置","Settings"),tr("连接诊断","Diagnostics"),tr("帮助","Help")};
    vector<string> shortTitles={tr("总览","Home"),tr("历史","History"),tr("设置","Settings"),tr("诊断","Logs"),tr("帮助","Help")};
    Components tabs;
    int available=0;
    bool abbreviate=false,numbers=true,wideTabs=false;
    for(int i=0;i<5;++i){
        tabs.push_back(Make<Action>([&,i](Face f){
            const bool current=tab==i;
            const auto& label=abbreviate?shortTitles[i]:titles[i];
            const auto pad=wideTabs?"  ":" ";
            Elements words;
            if(numbers)words.push_back(line(to_string(i+1)+" ",f.pressed?ink:current?sea:muted));
            words.push_back(line(label,f.foreground(current?sea:soft))|bold);
            auto tabFace=hbox({text(pad),hbox(move(words)),text(pad)});
            if(ui.roomy||opts.window)tabFace=vbox({text(""),tabFace,text("")});
            if(current)tabFace=tabFace|reflect(pixel.selected);
            return tabFace|bgcolor(f.background(current?slate:rail));
        },[&,i]{select(i);}));
    }
    auto nav=Container::Horizontal(tabs);
    auto pages=Container::Tab({home,library,prefs,diagnostics,help},&tab);
    auto normal=Container::Vertical({nav,pages});
    int view=0;
    auto body=Container::Tab({normal,question,detailActions},&view);
    auto currentView=[&]{return detail?2:confirm.empty()?0:1;};
    auto render=Renderer(body,[&]{
        auto bounds=dimensions();
        if(animating){
            const auto dt=started?Clock::now()-*started:Clock::duration::zero();
            if(dt<introDuration&&!ending){
                pixel.introMs=int(chrono::duration_cast<chrono::milliseconds>(dt).count());
                if(pixel.introMs<streamMs)return startup(pixel.introMs/28,bounds.dimx,bounds.dimy);
            }else{
                pixel.introMs=-1;
                animating=false;
            }
        }
        pixel.headline={};pixel.recent={};pixel.selectedRecord=-1;
        ui.resize(bounds);
        available=max(1,bounds.dimx-4);
        const bool largeLogo=ui.roomy&&bounds.dimx>=72;
        const int logo=opts.window?PixelHost::logoColumns:largeLogo?13:5;
        const int controls=opts.window?PixelHost::controlColumns:0;
        const int free=bounds.dimx-logo-controls;
        auto tabWidth=[](const vector<string>& labels){
            int total=0;
            for(const auto& label:labels)total+=string_width(label)+2;
            return total;
        };
        // Reserve the native buttons first. Budget using localized cell
        // widths so a long English tab cannot become a window command.
        abbreviate=free<tabWidth(titles)+12;
        int used=tabWidth(abbreviate?shortTitles:titles);
        numbers=free>=used+10;
        if(numbers)used+=10;
        const string version=" v" FCC_VERSION " ";
        const bool showVersion=free-used>=string_width(version)+2;
        wideTabs=free-used-(showVersion?string_width(version):0)>=12;
        Elements labels;
        for(auto& t:tabs)labels.push_back(t->Render());
        Elements navigation{opts.window||animating?text(string(logo,' ')):terminalLogo(largeLogo)|vcenter,
            hbox(move(labels))|reflect(pixel.tabs),filler()};
        if(showVersion)navigation.push_back(line(version,soft)|vcenter);
        if(controls)navigation.push_back(text(string(controls,' ')));
        auto bar=hbox(move(navigation))|bgcolor(rail);
        Elements rows;
        if(!opts.window)rows.push_back(rule());
        const bool dashboardPage=tab==0&&!modal();
        if(ui.roomy&&!dashboardPage)rows.push_back(text(""));
        if(detail)rows.push_back(detailView());
        else if(confirm.empty())rows.push_back(pages->Render()|flex);
        else{
            Elements prompt{paragraph(confirm)|color(amber)};
            if(!stopTask.empty()){
                prompt.push_back(text(""));
                prompt.push_back(field(tr("当前规划","Plan"),clipped(clean(panel.title),28)));
                if(panel.live.info.budget)
                    prompt.push_back(field(tr("已用试排预算","Trials used"),format("{} / {}",panel.attempts,panel.live.info.budget),ice));
            }
            prompt.push_back(text(""));
            prompt.push_back(hbox({no->Render(),filler(),yes->Render()}));
            auto box=dashboard::padded(vbox(move(prompt)),2)|ftxui::size(WIDTH,EQUAL,min(54,ui.width-2))|bgcolor(rail);
            rows.push_back(box|borderStyled(LIGHT,stroke)|center|flex);
        }
        if(!dashboardPage&&(status.empty()||modal())){
            auto tip=tr("1–5 页面   Tab 切换   Enter 确认   W 网页   Esc 返回   Ctrl+C 退出",
                        "1–5 Pages  Tab Focus  Enter Select  W Web  Esc Back  Ctrl+C Quit");
            const int room=ui.width;
            if(string_width(tip)>room)tip=tr("1–5 页面   Tab 切换   W 网页   Ctrl+C 退出","1–5 Pages   Tab Focus   W Web   Ctrl+C Quit");
            if(string_width(tip)>room)tip=tr("Esc 返回   Ctrl+C 退出","Esc Back   Ctrl+C Quit");
            if(tab==1)tip=tr("/ 搜索    Enter 查看双图    Esc 返回","/ Search   Enter View both diagrams   Esc Back");
            if(modal())tip=tr("Enter 确认选择    Esc 返回","Enter Select   Esc Back");
            rows.push_back(line(tip,soft));
        }else if(!dashboardPage)rows.push_back(line(clipped(status,available),failed?amber:soft));
        auto content=vbox(move(rows))|flex;
        if(!dashboardPage)content=dashboard::padded(content,ui.margin)|flex;
        auto page=vbox({bar,content})|color(paper)|bgcolor(ink);
        if(!animating)return page;
        const int headerRows=ui.roomy||opts.window?3:1;
        Elements layers{page,make_shared<PagePrint>(pixel.introMs,headerRows)};
        if(!opts.window)layers.push_back(terminalTransition(pixel.introMs,bounds.dimx,bounds.dimy,largeLogo,headerRows));
        return dbox(move(layers));
    });
    auto root=CatchEvent(render,[&](Event e){
        if(e==Event::Custom){
            if(ending){leave();return true;}
            if(releases.ready()){
                auto message=releases.collect();
                if(!message.empty())show(move(message));
            }
            auto now=jobs.overview();
            if(now.lastArchive!=panel.lastArchive){recent=0;refresh();}
            panel=move(now);
            return true;
        }
        if(e==Event::CtrlC){quit();return true;}
        // Do not let a focus event, resize, click or key from the launcher
        // either dismiss the intro or activate a control underneath it.
        if(animating)return true;
        if(!e.is_mouse()||e.mouse().motion==Mouse::Pressed)jobs.interacted();
        if(modal()){
            if(e==Event::Escape){dismiss();return true;}
            return false;
        }
        if(e==Event::Escape){select(0);tabs[0]->TakeFocus();return true;}
        if(e==Event::F1){select(4);tabs[4]->TakeFocus();return true;}
        if(tab==0&&recentCount()){
            if(e==Event::ArrowUp||e==Event::ArrowDown){
                moveRecent(e==Event::ArrowUp?-1:1);
                tabs[0]->TakeFocus();
                return true;
            }
            if(e==Event::Return&&(tabs[0]->Focused()||next->Focused())){details();return true;}
        }
        if(e==Event::Tab||e==Event::TabReverse){
            Components order{tabs[tab]};
            collectControls(pages->ActiveChild(),order);
            if(order.size()==1)return false;
            auto focus=ranges::find_if(order,[](const Component& c){return c->Focused();});
            const size_t current=focus==order.end()?0:size_t(focus-order.begin());
            const size_t step=e==Event::Tab?1:order.size()-1;
            order[(current+step)%order.size()]->TakeFocus();
            return true;
        }
        if(search->Focused()||udpField->Focused()||httpField->Focused()||historyField->Focused()
             ||limitField->Focused()||idleField->Focused()){
            if(e==Event::Return&&search->Focused()){openEntry();return true;}
            return false;
        }
        if(e.is_character()&&e.character().size()==1){
            char c=e.character()[0];
            if(c>='1'&&c<='5'){select(c-'1');tabs[tab]->TakeFocus();return true;}
            if(c=='w'||c=='W'){browse("");return true;}
            if(c=='/'&&tab==1){search->TakeFocus();return true;}
        }
        return false;
    });
    uint64_t version=0;
    auto gameState=panel.game;
    auto tick=[&]{
        if(jobs.idleExpired())requestShutdown();
        if(ending||animating||releases.ready())return true;
        const auto info=jobs.overview();
        bool changed=info.revision!=version||info.running||gameState!=info.game;
        gameState=info.game;
        version=info.revision;
        return changed;
    };
    auto afterDraw=[&]{
        if(animating&&!started)started=Clock::now();
        if((!animating||pixel.introMs>=streamMs)&&!indexLoaded){
            refresh();
            return true;
        }
        return false;
    };
#ifdef _WIN32
    if(opts.window){
        pixel.run(root,tick,[&]{
            const int nextView=currentView();
            bool redraw=afterDraw()||view!=nextView;
            view=nextView;
            return redraw;
        },quit,animating);
        return;
    }
#endif
    // Switching between the main page and a confirmation also switches the
    // focus tree: hidden actions must never intercept a click.
    Loop loop(&screen,root);
#ifdef _WIN32
    // Deliver Ctrl+C as an input event, so it follows the same confirmation
    // as the exit button. Loop restores the original mode on destruction.
    HANDLE input=GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode{};
    ensure(GetConsoleMode(input,&mode)&&SetConsoleMode(input,mode&~ENABLE_PROCESSED_INPUT),
           tr("无法配置终端快捷键","Could not configure terminal shortcuts"));
    // The alternate buffer inherits the shell cursor on some Windows hosts.
    // Home inside that buffer before the first frame and mouse hit testing.
    std::cout<<"\033[2J\033[H"<<std::flush;
#endif
    loop.RunOnce();
    if(animating)started=Clock::now();
    jthread updates([&](stop_token stop){
        while(!stop.stop_requested()){
            this_thread::sleep_for(chrono::milliseconds(animating?28:200));
            if(stop.stop_requested())break;
            if(tick())screen.PostEvent(Event::Custom);
            if(ending)break;
        }
    });
    while(!loop.HasQuitted()){
        int nextView=currentView();
        if(view!=nextView){
            view=nextView;
            screen.PostEvent(Event::Custom);
        }
        loop.RunOnceBlocking();
        // A preview, like the initial splash, is timed from the first
        // completed draw, never from process or console creation.
        if(afterDraw())screen.PostEvent(Event::Custom);
    }
}
} // namespace fcc
