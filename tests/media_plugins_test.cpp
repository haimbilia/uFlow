#include "media_plugin_vm.hpp"
#include "plugin_content_types.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
using namespace UFlowPlugins;
namespace fs=std::filesystem;
int main(int argc,char **argv){
    assert(argc>=2);fs::path app=fs::absolute("sd/wiiu/apps/uFlow");fs::create_directories(app);
    Store store(app);assert(store.Installed().empty() && store.Inbox().empty());
    auto source=app/"plugin-inbox/GameTDB.ufplugin";fs::copy_file(argv[1],source);
    assert(store.Inbox().size()==1);
    auto p=store.Install(source);assert(p.id=="gametdb" && p.HasMedia() && p.actions.empty() && p.settings.size()==3);
    VM vm(ReadPackage(p.path));
    assert(vm.Text("identify",{"wiiu","1234","WUP-P-AMKE","0001"})=="AMKE01");
    assert(vm.Art({"wii","RMGE01","front","en"}).front()=="https://art.gametdb.com/wii/cover/US/RMGE01.png");
    assert(!vm.Allows("http://art.gametdb.com/path") && !vm.Allows("https://art.gametdb.com.example.org/path"));
    store.Set(p,"front",false);assert(!Store(app).Installed().front().settings.front().enabled);
    store.Install(source);assert(!store.Installed().front().settings.front().enabled);
    store.Set(p,"front",true);p=store.Installed().front();
    std::vector<GameEntry> games(3);
    fs::create_directories("mk/meta");std::ofstream("mk/meta/meta.xml")<<"<menu><product_code>WUP-P-AMKE</product_code><company_code>0001</company_code></menu>";
    games[0].titleId="000500001010ec00";games[0].absolutePath="mk";
    games[1].platform=Platform::Wii;games[1].titleId="RMGE01";games[1].libraryId="wii";
    games[2].platform=Platform::GameCube;games[2].titleId="GALP01";games[2].libraryId="gamecube";
    auto titles=Titles(games);assert(titles.size()==3);
    const std::string root=(app/"media").string();
    std::vector<MediaSource> sources={{MediaType::Cover,-1,root+"/shared"},{MediaType::Cover,-1,root+"/wii",true,0,"wii"},
        {MediaType::FullCover,-1,root+"/sleeves"},{MediaType::Metadata,-1,root+"/info"}};
    if(argc>2){
        Job job;
        for(int pass=0;pass<3;++pass){
            if(pass==0){store.Set(p,"front",false);p=store.Installed().front();}
            if(pass==1){store.Set(p,"front",true);p=store.Installed().front();}
            job.Start(p,titles,sources,"en");
            while(job.Poll().busy)std::this_thread::sleep_for(std::chrono::milliseconds(50));
            auto s=job.Poll();std::cerr<<s.message<<'\n';
            assert(s.message.starts_with("Finished") && !s.failures);
            assert(s.images==(pass<2?3u:0u) && s.metadata==(pass==0?3u:0u));
            assert(job.TakeRefresh()==(pass<2));
        }
        assert(fs::exists(root+"/wii/rmge01.png") && !fs::exists(root+"/shared/rmge01.png"));
        EnrichLibraryMedia(games,{},&sources);
        for(const auto &g:games)assert(!g.description.empty()&&!g.coverPath.empty()&&!g.fullCoverPath.empty());
    }
    store.Uninstall(p);assert(store.Installed().empty() && fs::exists(source));
    const auto general=app/"plugin-inbox/LibraryBookmark.ufplugin";
    const auto example=fs::path(__FILE__).parent_path().parent_path()/"examples/plugins/LibraryBookmark.ufplugin";
    if(const char *file=std::getenv("UFLOW_GENERAL_PLUGIN_FIXTURE"))fs::copy_file(file,general);
    else fs::copy_file(example,general);
    auto bookmark=store.Install(general);
    assert(!bookmark.HasMedia() && bookmark.actions.size()==2);
    games[1].name="Galaxy";
    const std::vector<size_t> visible={2,1,0},empty;
    auto invoke=[&](const char *id,size_t selected){return store.RunAction(bookmark,id,{games,visible,selected,"en"});};
    assert(invoke("recall",0).message=="Save a bookmark first.");
    assert(store.RunAction(bookmark,"remember",{games,empty,0,"en"}).message=="Select a game first.");
    assert(invoke("remember",1).message=="Bookmarked: Galaxy");
    store.Set(bookmark,"show-name",false);store.Uninstall(bookmark);store.Install(general);
    bookmark=Store(app).Installed().front();
    assert(invoke("recall",0).select==2 && invoke("remember",1).message=="Bookmark saved.");
    auto mixed=ReadPackage(source);
    const auto end=mixed.rfind("return ____exports");assert(end!=mixed.npos);
    mixed.replace(0,std::string("-- uFlow media plugin 1").size(),"-- uFlow plugin 1");
    mixed.replace(mixed.rfind("return ____exports"),std::string::npos,
        "return {api=1,id='mixed',name='Mixed',version='1',media=____exports,"
        "actions={{id='bad',label='Bad'}},run=function(id,v,s) s.test='discard'; return {select=v.count+1} end}");
    const auto hybrid=app/"plugin-inbox/Hybrid.ufplugin";
    std::ofstream(hybrid,std::ios::binary)<<mixed;auto both=store.Install(hybrid);
    assert(both.HasMedia() && both.actions.size()==1);
    VM mixedVm(ReadPackage(both.path));assert(mixedVm.Text("identify",{"wii","rmge01","",""})=="RMGE01");
    bool rejected=false;
    try{store.RunAction(both,"bad",{games,visible,0,"en"});}catch(const std::runtime_error&){rejected=true;}
    assert(rejected && !fs::exists(app/"plugins/mixed.state.json"));
    store.Uninstall(bookmark);store.Uninstall(both);assert(store.Installed().empty());
    const auto toolFile=app/"plugin-inbox/LibraryTools.ufplugin";
    const char *toolsFixture=std::getenv("UFLOW_TOOLS_PLUGIN_FIXTURE");
    fs::copy_file(toolsFixture?fs::path(toolsFixture):example.parent_path()/"LibraryTools.ufplugin",toolFile);
    auto tools=store.Install(toolFile);
    assert(tools.filters.size()==1 && tools.sorts.size()==1 && tools.subtitles.size()==1 && tools.jobs.size()==1);
    games[0].developer="Z";games[1].developer="A";games[2].developer="A";
    games[0].publisher="Studio";games[0].releaseYear="2001";games[1].publisher.clear();games[1].releaseYear.clear();games[2].publisher="Other";
    auto items=visible;ApplyLibraryRule(tools,"publisher",true,games,items);
    assert((items==std::vector<size_t>{2,0}));
    items={0,1,2};ApplyLibraryRule(tools,"developer",false,games,items);
    assert((items==std::vector<size_t>{1,2,0}));
    SubtitleRenderer subtitle;assert(subtitle.Render(tools,"credits",games[0])=="Studio (2001)");
    assert(subtitle.Render(tools,"credits",games[1]).empty());
    assert(tools.contentTypes[0].id=="plugin.library-tools.ds" && tools.contentTypes[0].launcherId=="noods");
    auto custom=tools.contentTypes.front();custom.name="My DS";
    std::vector<LibraryDefinition> types={custom};PluginContentTypes::Replace(tools.contentTypes);
    PluginContentTypes::Merge(types);assert(types.size()==1 && types[0].name=="My DS");
    PluginContentTypes::Replace({});PluginContentTypes::Merge(types);assert(types.empty());
    assert(tools.prompts.at("tally").choices.front().id=="start");
    UtilityJob job;job.Start(store,tools,"tally",{games,visible,0,"en"},"start");
    while(job.Poll().busy)std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(job.Poll().percent==100 && job.Poll().message=="2 of 3 games have a publisher.");
    assert(store.RunAction(tools,"result",{games,empty,0,"en"}).message==job.Poll().message);
    auto slow=app/"plugin-inbox/slow.ufplugin";
    std::ofstream(slow)<<"-- uFlow plugin 1\nreturn {api=1,id='slow',name='Slow',version='1',jobs={{id='wait',label='Wait',run=function(v,s,report) s.changed='yes';report(33,'Working');while true do end end}}}";
    auto slowPkg=store.Install(slow);
    job.Start(store,slowPkg,"wait",{games,empty,0,"en"},"");
    for(int i=0;i<1000 && job.Poll().percent!=33;++i)std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(job.Poll().percent==33);job.Cancel();
    while(job.Poll().busy)std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(job.Poll().message=="Job cancelled." && !fs::exists(app/"plugins/slow.state.json"));
    store.Uninstall(tools);store.Uninstall(slowPkg);assert(store.Installed().empty());
    std::cout<<"PASS: filters, stable sort keys, subtitles, content type registration, dialog choices, background progress, cancellation and state rollback\n";
    if(argc>2)assert(fs::exists(root+"/wii/rmge01.png"));
    std::cout<<"PASS: single-file install, callbacks, settings persistence, scopes and uninstall\n";
}
