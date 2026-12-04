    enum class PluginPage { Closed, Installed, Inbox, Manage, Settings, Confirm, Dialog };
    PluginPage pluginPage_=PluginPage::Closed;
    UFlowPlugins::Store pluginStore_{"fs:/vol/external01/wiiu/apps/uFlow"};
    UFlowPlugins::Job pluginJob_;
    mutable bool pluginsRead_=false;
    mutable std::vector<UFlowPlugins::Package> plugins_;
    std::vector<std::filesystem::path> pluginInbox_;
    UFlowPlugins::Package activePlugin_;
    std::string pluginNotice_,runningPlugin_;
    int pluginRow_=0,dialogOriginRow_=0;
    UFlowPlugins::UtilityJob utilityJob_;
    UFlowPlugins::SubtitleRenderer subtitleRenderer_;
    std::string pendingCommand_,subtitleText_;
    const GameEntry *subtitleGame_=nullptr;
    bool subtitleFavorite_=false;
    size_t subtitleStart_=0;
    bool SubtitleRow(int row)const{return row>=static_cast<int>(subtitleStart_)+LibrarySort::Count;}
    void DrawPluginSubtitle(){
        if(preferences_.pluginSubtitle.empty() || BrowsingSystems() || OverlayOpen())return;
        const auto *game=Selected();if(!game)return;
        if(game!=subtitleGame_ || subtitleFavorite_!=game->favorite){
            subtitleGame_=game;subtitleFavorite_=game->favorite;subtitleText_.clear();
            auto it=std::find_if(browserRules_.begin()+subtitleStart_,browserRules_.end(),[&](const auto &r){return r.key==preferences_.pluginSubtitle;});
            if(it!=browserRules_.end())try{
                subtitleText_=subtitleRenderer_.Render(plugins_.at(it->plugin),it->id,*game);
            }catch(const std::exception &e){SetStatus(e.what(),6000);preferences_.pluginSubtitle.clear();}
        }
        if(!subtitleText_.empty()){
            auto panel=SwitchBackground();panel.a=225;
            FillRoundedRect(renderer_,{292,584,696,36},12,panel);
            const int width=std::min(660,TextWidth(subtitleText_,2));
            DrawFittedText(renderer_,subtitleText_,640-width/2,591,660,2,SwitchInk());
        }
    }
    const std::vector<UFlowPlugins::Package> &InstalledPlugins()const{
        if(!pluginsRead_){plugins_=pluginStore_.Installed();pluginsRead_=true;}return plugins_;
    }
    struct BrowserRule {
        size_t plugin;
        std::string id, key, label;
        bool filter;
    };
    std::vector<BrowserRule> browserRules_;
    int pluginSorts_=0;
    int SortCount() const { return LibrarySort::Count+pluginSorts_; }
    int BrowserRuleCount() const { return LibrarySort::Count+static_cast<int>(browserRules_.size()); }
    const BrowserRule *Rule(int row) const {
        int i=row-LibrarySort::Count;
        return i>=0 && i<int(browserRules_.size())?&browserRules_[i]:nullptr;
    }
    int ActiveSort() const {
        for(int i=LibrarySort::Count;i<SortCount();++i)if(Rule(i)->key==preferences_.pluginSort)return i;
        return preferences_.sortMode;
    }
    bool RuleSelected(int row) const {
        const auto *rule=Rule(row);
        if(rule && SubtitleRow(row))return rule->key==preferences_.pluginSubtitle;
        return rule && rule->filter?preferences_.pluginFilter==rule->key:row==ActiveSort();
    }
    std::string RuleLabel(int row) const {
        const auto *rule=Rule(row);
        return rule?(SubtitleRow(row)?"Subtitle: ":rule->filter?"Filter: ":"")+rule->label:LibrarySort::Name(row);
    }
    int SortFirst() const { return std::max(0,sortChoice_-6); }
    void RefreshPluginCatalog(){
        pluginsRead_=false;const auto &packages=InstalledPlugins();
        browserRules_.clear();
        std::vector<LibraryDefinition> types;
        for(size_t i=0;i<packages.size();++i){
            const auto &p=packages[i];
            types.insert(types.end(),p.contentTypes.begin(),p.contentTypes.end());
            for(const auto &s:p.sorts)browserRules_.push_back({i,s.id,p.id+"."+s.id,s.label,false});
        }
        pluginSorts_=static_cast<int>(browserRules_.size());
        for(size_t i=0;i<packages.size();++i)for(const auto &f:packages[i].filters){
            if(browserRules_.size()==static_cast<size_t>(pluginSorts_))browserRules_.push_back({0,"","","All games",true});
            browserRules_.push_back({i,f.id,packages[i].id+"."+f.id,f.label,true});
        }
        subtitleStart_=browserRules_.size();
        for(size_t i=0;i<packages.size();++i)for(const auto &s:packages[i].subtitles){
            if(browserRules_.size()==subtitleStart_)browserRules_.push_back({0,"","","Off",false});
            browserRules_.push_back({i,s.id,packages[i].id+"."+s.id,s.label,false});
        }
        bool invalidated=false;
        auto restore=[&](std::string &key,size_t start,size_t end){
            if(!key.empty() && std::none_of(browserRules_.begin()+start,browserRules_.begin()+end,[&](const auto &r){return r.key==key;})){key.clear();invalidated=true;}
        };
        restore(preferences_.pluginSort,0,pluginSorts_);
        restore(preferences_.pluginFilter,pluginSorts_,subtitleStart_);
        restore(preferences_.pluginSubtitle,subtitleStart_,browserRules_.size());
        if(invalidated)QueueSettingsSave();
        subtitleRenderer_.Reset();subtitleGame_=nullptr;
        PluginContentTypes::Replace(std::move(types));
        libraries_=LoadLibraries();
    }
    void SortAndFilterGames(std::vector<size_t> &view,std::chrono::steady_clock::time_point deadline){
        LibrarySort::Apply(view,games_,preferences_.pluginSort.empty()?preferences_.sortMode:0,history_);
        for(bool filter:{true,false}){
            auto &key=filter?preferences_.pluginFilter:preferences_.pluginSort;
            if(key.empty())continue;
            auto end=browserRules_.begin()+subtitleStart_;
            auto it=std::find_if(browserRules_.begin(),end,[&](const auto &r){return r.filter==filter && r.key==key;});
            if(it==end)continue;
            try{UFlowPlugins::ApplyLibraryRule(plugins_.at(it->plugin),it->id,filter,games_,view,deadline);}
            catch(const std::exception &err){SetStatus(it->label+": "+err.what(),6000);}
        }
    }
    void OpenPlugins(){
        pluginPage_=PluginPage::Installed;pluginRow_=0;pluginNotice_.clear();
    }
    void RunPlugin(const UFlowPlugins::Package &p){
        if(pluginJob_.Poll().busy){
            if(runningPlugin_==p.id){pluginJob_.Cancel();SetStatus("CANCELLING DOWNLOAD");}
            else SetStatus("ANOTHER PLUGIN IS RUNNING");
            return;
        }
        if(pluginJob_.TakeRefresh() && RequestMediaRefresh())sourceMediaRefreshPending_=true;
        try{
            pluginJob_.Start(p,UFlowPlugins::Titles(games_),mediaSources_,ConsoleLanguage::Tags[ConsoleLanguage::Current()]);
            runningPlugin_=p.id;pluginNotice_.clear();SetStatus("STARTED "+p.name);
        }catch(const std::exception &e){SetStatus(e.what());}
    }
    std::vector<std::string> PluginRows()const{
        std::vector<std::string> rows;
        switch(pluginPage_){
        case PluginPage::Installed:
            rows.push_back("Install plugin from SD");
            for(const auto &p:InstalledPlugins())rows.push_back(p.name+"   "+p.version);
            break;
        case PluginPage::Inbox:for(const auto &p:pluginInbox_)rows.push_back(p.filename().string());break;
        case PluginPage::Manage:
            for(const auto &action:activePlugin_.actions)rows.push_back(action.label);
            for(const auto &job:activePlugin_.jobs){
                auto s=utilityJob_.Poll();
                rows.push_back(s.busy && s.plugin==activePlugin_.id && s.id==job.id?"Cancel "+job.label:job.label);
            }
            if(activePlugin_.HasMedia())rows.push_back(pluginJob_.Poll().busy && runningPlugin_==activePlugin_.id?"Cancel download":activePlugin_.action);
            rows.push_back("Settings");rows.push_back("Uninstall");break;
        case PluginPage::Settings:for(const auto &setting:activePlugin_.settings)rows.push_back(setting.label);break;
        case PluginPage::Dialog:for(const auto &choice:activePlugin_.prompts.at(pendingCommand_).choices)rows.push_back(choice.label);break;
        case PluginPage::Confirm:rows={"Keep plugin","Uninstall "+activePlugin_.name};break;
        default:break;
        }
        return rows;
    }
    void ExecuteCommand(const std::string &id,const std::string &choice={}){
        auto work=utilityJob_.Poll();
        const bool job=std::any_of(activePlugin_.jobs.begin(),activePlugin_.jobs.end(),[&](const auto &j){return j.id==id;});
        if(work.busy && work.plugin==activePlugin_.id && job && work.id==id){utilityJob_.Cancel();pluginNotice_="Cancelling job.";return;}
        if(work.busy && (job || work.plugin==activePlugin_.id)){pluginNotice_="Wait for the running utility job.";return;}
        if(choice.empty() && activePlugin_.prompts.contains(id)){pendingCommand_=id;dialogOriginRow_=pluginRow_;pluginNotice_.clear();pluginPage_=PluginPage::Dialog;pluginRow_=0;return;}
        UFlowPlugins::ActionContext ctx{games_,visible_,selected_,ConsoleLanguage::Tags[ConsoleLanguage::Current()]};
        if(job){utilityJob_.Start(pluginStore_,activePlugin_,id,ctx,choice);pluginNotice_.clear();return;}
        const auto result=pluginStore_.RunAction(activePlugin_,id,ctx,choice);
        pluginNotice_=result.message;
        if(result.select){Move(static_cast<int>(result.select-1)-static_cast<int>(selected_));EnsureGridSelection();}
    }
    void PluginInput(int move,bool accept,bool back){
        if(back){
            pluginNotice_.clear();pluginRow_=pluginPage_==PluginPage::Dialog?dialogOriginRow_:0;
            if(pluginPage_==PluginPage::Dialog || pluginPage_==PluginPage::Confirm || pluginPage_==PluginPage::Settings)pluginPage_=PluginPage::Manage;
            else if(pluginPage_==PluginPage::Installed)pluginPage_=PluginPage::Closed;
            else pluginPage_=PluginPage::Installed;
            return;
        }
        auto rows=PluginRows();if(rows.empty())return;
        pluginRow_=std::clamp(pluginRow_+move,0,int(rows.size())-1);
        if(!accept)return;
        try{
            switch(pluginPage_){
            case PluginPage::Installed:
                pluginNotice_.clear();
                if(pluginRow_==0){pluginInbox_=pluginStore_.Inbox();pluginPage_=PluginPage::Inbox;}
                else{activePlugin_=plugins_.at(pluginRow_-1);pluginPage_=PluginPage::Manage;}
                pluginRow_=0;break;
            case PluginPage::Inbox:{
                if(pluginJob_.Poll().busy || utilityJob_.Poll().busy){pluginNotice_="Wait for the download to finish.";break;}
                // Persist the outgoing descriptor baseline for rows from earlier preview builds.
                if(std::any_of(libraries_.begin(),libraries_.end(),[](const auto &v){return !v.pluginName.empty();})
                   && !SaveLibraries(libraries_,false))throw std::runtime_error("Could not save content type overrides");
                auto p=pluginStore_.Install(pluginInbox_.at(pluginRow_));RefreshPluginCatalog();RebuildVisible(true);OpenPlugins();pluginNotice_="Installed "+p.name+" "+p.version;break;}
            case PluginPage::Manage:{
                const int actions=static_cast<int>(activePlugin_.actions.size());
                const int commands=actions+static_cast<int>(activePlugin_.jobs.size());
                if(pluginRow_<commands){
                    const auto &cmd=pluginRow_<actions?activePlugin_.actions[pluginRow_]:activePlugin_.jobs[pluginRow_-actions];
                    ExecuteCommand(cmd.id);break;
                }
                if(activePlugin_.HasMedia() && pluginRow_==commands){RunPlugin(activePlugin_);break;}
                pluginPage_=pluginRow_==static_cast<int>(rows.size())-2?PluginPage::Settings:PluginPage::Confirm;
                pluginRow_=0;break;}
            case PluginPage::Settings:{
                auto &setting=activePlugin_.settings.at(pluginRow_);pluginStore_.Set(activePlugin_,setting.id,!setting.enabled);
                setting.enabled=!setting.enabled;RefreshPluginCatalog();RebuildVisible();
                pluginNotice_=pluginJob_.Poll().busy && runningPlugin_==activePlugin_.id?"Saved for the next download.":"Settings saved.";break;}
            case PluginPage::Dialog:{
                auto choice=activePlugin_.prompts.at(pendingCommand_).choices.at(pluginRow_).id;
                pluginPage_=PluginPage::Manage;pluginRow_=dialogOriginRow_;ExecuteCommand(pendingCommand_,choice);break;
            }
            case PluginPage::Confirm:
                if(!pluginRow_){pluginPage_=PluginPage::Manage;break;}
                if(utilityJob_.Poll().busy && utilityJob_.Poll().plugin==activePlugin_.id){utilityJob_.Cancel();pluginNotice_="Cancelling. Select Uninstall again once stopped.";break;}
                if(pluginJob_.Poll().busy && runningPlugin_==activePlugin_.id){pluginJob_.Cancel();pluginNotice_="Cancelling. Select Uninstall again once stopped.";break;}
                pluginStore_.Uninstall(activePlugin_);RefreshPluginCatalog();RebuildVisible(true);OpenPlugins();pluginNotice_="Plugin uninstalled.";break;
            default:break;
            }
        }catch(const std::exception &e){pluginNotice_=e.what();}
    }
    void DrawPlugins(Color accent){
        const auto bg=SwitchBackground(),ink=SwitchInk();
        FillRoundedRect(renderer_,{70,92,1140,535},22,bg);
        auto title=pluginPage_==PluginPage::Installed?"Plugins":pluginPage_==PluginPage::Inbox?"Install plugin from SD":activePlugin_.name;
        if(pluginPage_==PluginPage::Settings)title+=" / Settings";
        if(pluginPage_==PluginPage::Dialog){
            const auto &prompt=activePlugin_.prompts.at(pendingCommand_);
            title=prompt.title;DrawFittedText(renderer_,prompt.text,110,165,1040,1,ink);
        }
        DrawFittedText(renderer_,title,110,128,1040,3,ink);
        const bool showSwitches=pluginPage_==PluginPage::Settings;
        auto rows=PluginRows();const int first=std::max(0,pluginRow_-5);
        for(int i=first;i<std::min(int(rows.size()),first+6);++i){
            const int y=190+(i-first)*52;SDL_Rect box{110,y,1050,44};
            DrawFocusButton(box,9,pluginRow_==i,accent);
            const int labelLeft=box.x+22;
            const int switchLeft=box.x+box.w-76;
            const int labelRight=showSwitches?switchLeft-16:box.x+box.w-22;
            DrawFittedText(renderer_,rows[i],labelLeft,y+11,labelRight-labelLeft,2,ink);
            if(showSwitches)DrawToggle(switchLeft,y+(box.h-26)/2,activePlugin_.settings[i].enabled,accent);
        }
        std::string text=pluginNotice_;
        if(text.empty() && pluginPage_==PluginPage::Inbox)text="Copy .ufplugin files to SD:/wiiu/apps/uFlow/plugin-inbox/";
        if(text.empty() && pluginPage_==PluginPage::Settings && rows.empty())text="This plugin has no settings.";
        auto utility=utilityJob_.Poll();
        if(text.empty() && utility.plugin==activePlugin_.id && pluginPage_==PluginPage::Manage)
            text=(utility.busy?std::to_string(utility.percent)+"%   ":"")+utility.message;
        auto s=pluginJob_.Poll();
        if(text.empty() && s.busy)text=s.current+"   "+std::to_string(s.done)+" / "+std::to_string(s.total);
        if(text.empty() && !s.busy)text=s.message;
        if(pluginPage_!=PluginPage::Dialog)DrawFittedText(renderer_,text,110,522,1050,1,ink);
        DrawText(renderer_,showSwitches && !rows.empty()?"A  Toggle      B  Back":"A  Select      B  Back",110,573,2,ink);
    }
    void PluginTouch(int x,int y,int drag){
        if(drag){PluginInput(drag>0?-1:1,false,false);return;}
        if(y>=557 && y<620){PluginInput(0,x<235,x>=235);return;}
        if(x<110 || x>=1160 || y<190 || y>=502 || (y-190)%52>=44)return;
        int index=std::max(0,pluginRow_-5)+(y-190)/52;
        if(index<int(PluginRows().size())){pluginRow_=index;PluginInput(0,true,false);}
    }
#ifdef UFLOW_HOST_PREVIEW
    bool CheckPluginMenus(const std::string &output){
        const char *fixture=std::getenv("UFLOW_PLUGIN_FIXTURE");if(!fixture)return false;
        pluginStore_=UFlowPlugins::Store(std::filesystem::absolute("test-plugin-app"));
        const auto inbox=std::filesystem::absolute("test-plugin-app/plugin-inbox");
        pluginStore_.Inbox();std::filesystem::copy_file(fixture,inbox/"GameTDB.ufplugin",std::filesystem::copy_options::overwrite_existing);
        VisualPreview("settings");settingsCategory_=0;settingsSidebar_=false;settingsRow_=SettingsRowCount()-1;settingsAction_=-1;
        const auto accept=[&](){SettingsInput(0,0,true,false);};
        const auto back=[&](){SettingsInput(0,0,false,true);};
        accept();if(pluginPage_!=PluginPage::Installed)return false;
        accept();if(pluginPage_!=PluginPage::Inbox || pluginInbox_.size()!=1)return false;
        accept();if(pluginPage_!=PluginPage::Installed || InstalledPlugins().size()!=1)return false;
        SettingsInput(0,1);accept();SettingsInput(0,1);accept();
        if(pluginPage_!=PluginPage::Settings || activePlugin_.settings.size()!=3)return false;
        accept();if(activePlugin_.settings[0].enabled || !Render(0,output+"-settings.png"))return false;
        PluginTouch(1112,212,0);
        if(!activePlugin_.settings[0].enabled || !pluginStore_.Installed().front().settings[0].enabled)return false;
        back();back();back();if(pluginPage_!=PluginPage::Closed)return false;
        const auto rows=MediaRows();if(rows.back().kind!=MediaDirectoryRow::Plugin || rows.back().key!="gametdb")return false;
        OpenPlugins();SettingsInput(0,1);accept();SettingsInput(0,1);SettingsInput(0,1);accept();
        if(pluginPage_!=PluginPage::Confirm)return false;
        SettingsInput(0,1);accept();
        if(!InstalledPlugins().empty() || MediaRows().back().kind==MediaDirectoryRow::Plugin)return false;
        const char *example=std::getenv("UFLOW_GENERAL_PLUGIN_FIXTURE");
        if(example){
            const auto general=inbox/"LibraryBookmark.ufplugin";
            std::filesystem::copy_file(example,general,std::filesystem::copy_options::overwrite_existing);
            OpenPlugins();accept();SettingsInput(0,1);accept();SettingsInput(0,1);accept();
            if(pluginPage_!=PluginPage::Manage || activePlugin_.id!="library-bookmark" ||
               PluginRows()!=std::vector<std::string>{"Bookmark current game","Go to bookmarked game","Settings","Uninstall"} ||
               MediaRows().back().kind==MediaDirectoryRow::Plugin || visible_.size()<2)return false;
            games_[visible_[0]].titleId="first";games_[visible_[1]].titleId="second";
            selected_=0;accept();if(!pluginNotice_.starts_with("Bookmarked:"))return false;
            selected_=1;SettingsInput(0,1);accept();if(selected_!=0)return false;
            SettingsInput(0,1);accept();accept();if(activePlugin_.settings[0].enabled)return false;
            back();SettingsInput(0,1);SettingsInput(0,1);SettingsInput(0,1);accept();
            SettingsInput(0,1);accept();if(!InstalledPlugins().empty())return false;
            SDL_Log("PASS: general plugin actions, stored bookmark, library selection, settings, uninstall and Media isolation");
        }
        if(const auto *fixtureTools=std::getenv("UFLOW_TOOLS_PLUGIN_FIXTURE")){
            const auto file=inbox/"LibraryTools.ufplugin";std::filesystem::copy_file(fixtureTools,file,std::filesystem::copy_options::overwrite_existing);
            auto pkg=pluginStore_.Install(file);RefreshPluginCatalog();RebuildVisible();
            const std::string typeId="plugin.library-tools.ds";
            auto type=std::find_if(libraries_.begin(),libraries_.end(),[&](const auto &l){return l.id==typeId;});
            if(type==libraries_.end() || type->launcherId!="noods")return false;
            type->name="My DS homebrew";
            if(!SaveLibraries(libraries_,false))return false;
            const std::string folder="fs:/vol/external01/uFlow-plugin-test-roms";
            std::filesystem::create_directories(folder);
            std::ofstream(folder+"/demo.nds").put('x');std::ofstream(folder+"/skip.txt").put('x');
            ContentSource source;source.libraryId=typeId;source.platform=Platform::Files;source.path=folder;
            if(!SaveContentSources({source},false))return false;
            auto scanCount=[&](){auto scan=ScanLibrary();return std::count_if(scan.games.begin(),scan.games.end(),[&](const auto &g){return g.libraryId==typeId;});};
            if(scanCount()!=1)return false;
            if(SortCount()!=LibrarySort::Count+1 || BrowserRuleCount()!=LibrarySort::Count+5)return false;
            ApplySort(LibrarySort::Count);if(preferences_.pluginSort!="library-tools.developer")return false;
            ApplySort(LibrarySort::Count+2);if(preferences_.pluginFilter!="library-tools.publisher")return false;
            ApplySort(LibrarySort::Count+4);if(preferences_.pluginSubtitle!="library-tools.credits")return false;
            activePlugin_=pkg;pluginPage_=PluginPage::Manage;pluginRow_=1;accept();
            if(pluginPage_!=PluginPage::Dialog || !Render(0,output+"-dialog.png"))return false;
            back();if(utilityJob_.Poll().busy || pluginPage_!=PluginPage::Manage)return false;
            pluginRow_=1;accept();accept();back();
            for(int i=0;i<1000 && utilityJob_.Poll().busy;++i)SDL_Delay(2);
            if(utilityJob_.Poll().percent!=100)return false;
            pluginStore_.Uninstall(pkg);RefreshPluginCatalog();RebuildVisible();
            if(!preferences_.pluginFilter.empty() || !preferences_.pluginSort.empty() || !preferences_.pluginSubtitle.empty() || SortCount()!=LibrarySort::Count)return false;
            if(scanCount()!=0 || !SaveLibraries(libraries_,false))return false;
            pkg=pluginStore_.Install(file);RefreshPluginCatalog();
            if(std::none_of(libraries_.begin(),libraries_.end(),[&](const auto &l){return l.id==typeId && l.name=="My DS homebrew";}) || scanCount()!=1)return false;
            pluginStore_.Uninstall(pkg);RefreshPluginCatalog();
            SDL_Log("PASS: File extension scan, registered launcher, saved type overrides and directory recovery after reinstall");
            SDL_Log("PASS: Browser extension selection, dialog dismissal, background completion and uninstall cleanup");
        }
        SDL_Log("PASS: Plugins menu, SD install, options, Media action and uninstall through Settings input");return true;
    }
#endif
