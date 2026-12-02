// Optional full-screen artwork and navigation surfaces from a schema 3 package.
    bool FramedDetails() const {return SceneSkin() && !SkinSpec().layout.detailsFrame.empty();}
    bool FramedSettings() const {return SceneSkin() && !SkinSpec().layout.settingsFrame.empty();}
    bool PageControls() const {return SceneSkin() && !SkinSpec().layout.pageControls.empty();}
    static constexpr int pageRowY[]={218,289,344,399,453,508,563};
    static SDL_Rect PageTabRect(int tab){return {216,pageRowY[tab],445,pageRowY[tab+1]-pageRowY[tab]};}
    static constexpr const char *PageTabNames[]={"Synopsis","Launch game","Game stats","Content source","Media","Title information"};

    bool PageSprite(SDL_Rect source,SDL_Rect destination,Uint8 opacity=255){
        if(!PageControls())return false;
        const auto atlas=textures_.GetBackground(SkinSpec().root+"/"+SkinSpec().layout.pageControls);
        if(!atlas.texture)return false;
        SDL_ScaleMode previous;SDL_GetTextureScaleMode(atlas.texture,&previous);
        SDL_SetTextureScaleMode(atlas.texture,SDL_ScaleModeLinear);
        Uint8 previousAlpha=255;
        if(opacity!=255){SDL_GetTextureAlphaMod(atlas.texture,&previousAlpha);SDL_SetTextureAlphaMod(atlas.texture,opacity);}
        const bool drawn=SDL_RenderCopy(renderer_,atlas.texture,&source,&destination)==0;
        if(opacity!=255)SDL_SetTextureAlphaMod(atlas.texture,previousAlpha);
        SDL_SetTextureScaleMode(atlas.texture,previous);return drawn;
    }
    bool UsePageHelpers() const {return SceneSkin() && SkinSpec().layout.helperBadges;}
    void DrawPageHelper(SDL_Rect row,const std::string &binding,const std::string &caption,
                        bool right,bool focused=false,Color ink={250,250,249,255},int scale=2){
        static constexpr std::string_view letters="ABXY+-";
        const auto index=binding.size()==1?letters.find(binding.front()):letters.npos;
        const bool standard=index!=letters.npos;
        const int badge=binding.empty()?0:standard?36:std::clamp(TextWidth(binding,1)+12,36,std::max(36,row.w/2));
        const int gap=badge?8:0, width=std::max(1,row.w-badge-gap-8);
        const int left=right?row.x+4:row.x+4+badge+gap;
        const auto shown=FitTextWidth(caption,width,scale);
        const int x=right?left+width-TextWidth(shown,scale):left;
        const int y=PageCenteredY(shown,row,scale);
        DrawText(renderer_,shown,x+1,y+1,scale,{20,28,33,Uint8(165*ink.a/255)});
        DrawText(renderer_,shown,x,y,scale,ink);
        if(badge){
            const int bx=right?row.x+row.w-4-badge:row.x+4,top=row.y+(row.h-36)/2;
            if(standard)PageSprite({900+int(index)*36,220,36,36},{bx,top,36,36},ink.a);
            else{
                SkinSurface::Fill(renderer_,{float(bx),float(top+5),float(badge),26.f},13,{90,127,164,ink.a},{33,53,78,ink.a});
                const auto key=FitTextWidth(binding,badge-7,1);
                DrawText(renderer_,key,bx+badge/2,PageCenteredY(key,row,1),1,{255,255,255,ink.a},true);
            }
        }
        if(focused)DrawFocusFrame(row,6,{245,248,252,255});
    }
    // Keep curved corners and header/footer molding at their native size.
    void DrawPagePopup(SDL_Rect panel,bool alphabet,Uint8 alpha){
        const int sx[]={900,922,1238,1260},sy=alphabet?616:360;
        const int sourceY[]={sy,sy+64,sy+166,sy+224};
        const int x[]={panel.x,panel.x+22,panel.x+panel.w-22,panel.x+panel.w};
        const int y[]={panel.y,panel.y+64,panel.y+panel.h-(alphabet?58:109),panel.y+panel.h};
        SetColor(renderer_,{3,11,19,Uint8(145*alpha/255)});SDL_RenderFillRect(renderer_,nullptr);
        for(int j=0;j<3;++j)for(int i=0;i<3;++i)
            PageSprite({sx[i],sourceY[j],sx[i+1]-sx[i],sourceY[j+1]-sourceY[j]},
                       {x[i],y[j],x[i+1]-x[i],y[j+1]-y[j]},alpha);
    }
    void DrawPageLaunchOptions(){
        const auto box=LaunchOptionsLayout();
        DrawPagePopup({290,box.top,700,box.height},false,255);
        const Color ink{13,43,64,255},white{248,251,255,255};
        DrawText(renderer_,"Launch options",337,box.top+14,3,white);
        const int total=int(launchOptions_.size()),first=LaunchOptionsFirst();
        DrawFittedText(renderer_,launchOptionsName_,344,box.top+80,510,2,ink);
        if(total>int(kMaxLaunchOptions))
            DrawText(renderer_,std::to_string(launchOptionsChoice_+1)+" / "+std::to_string(total),898,box.top+84,1,ink,true);
        for(int i=first;i<std::min(total,first+int(kMaxLaunchOptions));++i){
            const int y=box.rows+(i-first)*box.step;
            const auto &option=launchOptions_[i];
            const bool selected=i==launchOptionsChoice_;
            PageSprite({900,selected?870:949,360,72},{340,y,600,box.row});
            const Color title=option.available?ink:Color{65,86,100,255};
            DrawFittedText(renderer_,option.title,362,y+5,540,2,title);
            DrawFittedText(renderer_,option.note,363,y+40,552,1,title);
        }
        const bool defaults=LaunchOptionsCanSetDefault();
        const int count=defaults?4:2,width=600/count;
        const char *keys[]={"A","+","Y","B"},*labels[]={"Launch","Game default","System default","Cancel"};
        for(int i=0;i<count;++i){
            const int action=!defaults && i==1?3:i;
            const SDL_Rect button{340+i*width,box.top+box.height-102,width-5,54};
            const bool defaultAction=action==1 || action==2;
            DrawPageHelper(button,keys[action],defaultAction?"":labels[action],i==count-1,
                           launchOptionsFooter_==i,white,defaults?1:2);
            if(defaultAction){
                const int x=button.x+48;
                DrawText(renderer_,action==1?"Game":"System",x,button.y+6,1,white);
                DrawText(renderer_,"default",x,button.y+26,1,white);
            }
        }
        if(!status_.empty()){
            std::istringstream lines(status_);std::string line;int y=box.top+box.height-46;
            while(y<box.top+box.height-14 && std::getline(lines,line)){
                DrawFittedText(renderer_,line,340,y,600,1,white,true);y+=18;
            }
        }
    }
    void DrawPageAlphabet(){
        const Uint8 alpha=Uint8(std::clamp(alphabetProgress_,0.f,1.f)*255);
        const Color white{249,253,242,alpha},ink{25,57,20,alpha};
        DrawPagePopup({79,235,1122,254},true,alpha);
        DrawText(renderer_,alphabetModeFilter_?"Filter by letter":"Browse by letter",117,250,3,white);
        const int first=alphabetModeFilter_?0:1,start=108+(first?19:0);
        const int highlight=start+int(std::lround((alphabetVisual_-first)*38));
        SkinSurface::Fill(renderer_,{float(start),330,float((28-first)*38),56},12,
                          {60,125,48,alpha},{103,171,71,alpha});
        SkinSurface::Border(renderer_,{float(start),330,float((28-first)*38),56},12,{45,99,37,alpha},false);
        SkinSurface::Fill(renderer_,{float(highlight+1),331,36,54},13,{245,255,215,alpha},{168,221,119,alpha});
        SkinSurface::Border(renderer_,{float(highlight+1),331,36,54},13,{252,255,244,alpha},false);
        for(int i=first;i<28;++i){
            const auto label=AlphabetLabel(i);const SDL_Rect cell{start+(i-first)*38,331,38,54};
            const int scale=i==0?1:2;
            const auto color=i==alphabetChoice_?ink:alphabetCounts_[i]?white:Color{193,213,178,alpha};
            DrawText(renderer_,label,cell.x+19,PageCenteredY(label,cell,scale),scale,color,true);
        }
        const auto count=alphabetCounts_[alphabetChoice_];
        DrawText(renderer_,AlphabetLabel(alphabetChoice_)+"  ·  "+std::to_string(count)+(count==1?" game":" games"),640,396,2,ink,true);
        const std::string modeKey=alphabetHeldMode_ && AlphabetConsumedBinding()!=0x40000?"L3":"X";
        DrawPageHelper({111,434,205,49},modeKey,"Change mode",false,false,white);
        DrawPageHelper({710,434,215,49},"B","Cancel",true,false,white);
        DrawPageHelper({930,434,239,49},alphabetHeldMode_?ActionButton(ControlAction::Alphabet):"A",
                       alphabetHeldMode_?"Release to apply":"Apply",true,false,white);
    }
    static int PageCenteredY(const std::string &text,const SDL_Rect &row,int scale){
        if(!gSmoothFonts[scale])return row.y+(row.h-7*scale)/2;
        int top=0,bottom=0,baseline=0;bool hasInk=false;
        for(size_t i=0;i<text.size();){
            const auto cp=Utf8::Next(text,i);if(cp<=32)continue;
            auto *font=FontForCodepoint(cp,scale);
            int minY=0,maxY=0;
            if(TTF_GlyphMetrics32(font,cp,nullptr,nullptr,&minY,&maxY,nullptr)!=0 || minY==maxY)continue;
            top=hasInk?std::max(top,maxY):maxY;bottom=hasInk?std::min(bottom,minY):minY;
            baseline=std::max(baseline,TTF_FontAscent(font));hasInk=true;
        }
        return hasInk?row.y+int(std::lround((row.h+top+bottom)*.5f))-baseline:
                      row.y+(row.h-TTF_FontHeight(gSmoothFonts[scale]))/2;
    }
    static std::string PageLabel(std::string value){
        for(size_t i=1;i<value.size();++i)if(value[i]>='A' && value[i]<='Z')value[i]=char(value[i]-'A'+'a');
        return value;
    }
    static std::string PageSystemLabel(std::string name){
        if(name=="Super Nintendo Entertainment System")return "Super Nintendo";
        if(name=="Nintendo Game Boy Advance")return "Game Boy Advance";
        return name;
    }
    void PageText(const std::string &text,int x,int y,int width,float horizontal,float vertical,Color ink){
        // Downsample the larger font face to preserve curves and fractional glyph advances.
        float sx,sy;SDL_RenderGetScale(renderer_,&sx,&sy);
        SDL_RenderSetScale(renderer_,sx*horizontal,sy*vertical);
        DrawFittedText(renderer_,text,int(std::lround(x/horizontal)),int(std::lround(y/vertical)),
                       int(width/horizontal),5,ink,false,true);
        SDL_RenderSetScale(renderer_,sx,sy);
    }
    void DrawPageSynopsis(const GameEntry &game,Color ink){
        const SDL_Rect picture{678,227,412,211};
        bool hasArt=!game.backgroundPath.empty() && SceneImage(game.backgroundPath,picture,true);
        if(!hasArt)hasArt=SceneCoverImage(game,picture,false,3);
        if(hasArt){
            PageSprite({0,866,423,6},{673,222,423,6});
            PageSprite({0,872,423,6},{673,438,423,6});
            PageSprite({886,866,5,210},{673,228,5,210});
            PageSprite({893,866,6,210},{1090,228,6,210});
        }
        const int firstY=hasArt?453:225,capacity=hasArt?2:11;
        const std::string body=game.description.empty()?"No synopsis available.":game.description;
        // Fit the words to the actual game font and keep long descriptions pageable.
        std::vector<std::string> lines;
        std::istringstream input(body);std::string paragraph;
        while(std::getline(input,paragraph)){
            std::istringstream words(paragraph);std::string line,word;
            while(words>>word){
                if(!line.empty() && TextWidth(line+" "+word,5)*.441f>420){lines.push_back(line);line.clear();}
                if(!line.empty())line+=' ';
                line+=word;
            }
            lines.push_back(line);
        }
        const int pages=std::max(1,(int(lines.size())+capacity-1)/capacity),page=(detailsPage_%pages+pages)%pages;
        for(int i=0;i<capacity && page*capacity+i<int(lines.size());++i)
            PageText(lines[page*capacity+i],679,firstY+i*23,420,.441f,.466f,ink);
        if(!PageSprite({game.favorite?425:0,887,422,54},{676,503,422,54})){
            DrawDetailsButton({679,507,415,47},false,SwitchAccent());
            DrawFittedText(renderer_,game.favorite?"Favorite     On":"Favorite     Off",706,513,355,2,ink);
        }
        if(pages>1)DrawFittedText(renderer_,std::to_string(page+1)+" / "+std::to_string(pages),1000,561,92,1,ink,true);
    }
    void DrawPageLauncher(const GameEntry &game,Color ink){
        DrawFittedText(renderer_,"Game launcher",679,216,418,3,ink);
        const auto selected=gameLaunchers_.find(LauncherGameKey(game));
        const auto value=selected==gameLaunchers_.end()?std::string("Use default"):GameLauncherLabel(game,selected->second);
        const int count=DetailsGameRows();
        for(int i=0;i<count;++i){
            const bool focus=detailsPanelFocus_&&detailsPanelRow_==i;
            const int y=257+51*i;
            if(!PageSprite({focus?0:435,944,431,focus?55:51},{674,y,431,51}))
                DrawDetailsButton({679,y+2,419,46},focus,SwitchAccent());
            if(i==1){
                DrawFittedText(renderer_,"Game launcher",697,y+10,174,2,ink);
                DrawFittedText(renderer_,value,885,y+10,180,2,ink,true);
                if(focus){DrawText(renderer_,"<",868,y+10,2,ink);DrawText(renderer_,">",1074,y+10,2,ink);}
            }else{
                const std::string label=i==0?"Launch game":i==count-1?"Launcher settings":SavedInjection(game)?"Re-inject ROM":"Inject ROM";
                DrawFittedText(renderer_,label,697,y+10,371,2,ink);
                DrawFittedText(renderer_,">",1067,y+9,24,2,ink);
            }
        }
    }
    void DrawPageInformation(const GameEntry &game,Color ink){
        const auto body=DetailsInformation(game);
        DrawFittedText(renderer_,PageTabNames[detailsRow_],678,219,418,3,ink);
        std::vector<std::string> lines;
        std::istringstream source(body);std::string paragraph;
        while(std::getline(source,paragraph)){
            if(paragraph.empty()){lines.emplace_back();continue;}
            size_t start=0;
            while(start<paragraph.size()){
                size_t end=start,lastSpace=start;
                for(;end<paragraph.size();){
                    if(paragraph[end]==' ')lastSpace=end;
                    size_t next=end;Utf8::Next(paragraph,next);
                    if(end>start && TextWidth(paragraph.substr(start,next-start),2)>413)break;
                    end=next;
                }
                if(end<paragraph.size()&&lastSpace>start)end=lastSpace;
                lines.push_back(paragraph.substr(start,end-start));
                start=end;while(start<paragraph.size()&&paragraph[start]==' ')++start;
            }
        }
        constexpr int count=10;const int pages=std::max(1,(int(lines.size())+count-1)/count);
        const int page=(detailsPage_%pages+pages)%pages;
        for(int i=0;i<count && page*count+i<int(lines.size());++i)
            DrawFittedText(renderer_,lines[page*count+i],678,264+i*26,417,2,ink);
        if(pages>1)DrawFittedText(renderer_,std::to_string(page+1)+" / "+std::to_string(pages),915,535,179,1,ink,true);
    }
    static SDL_Rect PageMediaButton(int column,int count){
        const int stride=420/count;
        return {677+column*stride,512,stride-5,43};
    }
    void DrawPageMedia(const GameEntry &game,Color accent,Color ink){
        
        const std::string paths[]={game.previewPath,game.coverPath,game.backCoverPath,game.spinePath,game.fullCoverPath,game.defaultSleevePath,game.backgroundPath,game.logoPath};
        const char *names[]={"Video","Front cover","Back cover","Spine","Full sleeve","Default sleeve","Background","Logo"};
        const int index=(detailsPage_%8+8)%8;
        DrawFittedText(renderer_,std::string("Media / ")+names[index],677,219,417,3,ink);
        
        const SDL_Rect frame{678,265,415,233};
        if(index==0){
            if(detailsVideo_.Ready()){
                SDL_Rect old;SDL_RenderGetViewport(renderer_,&old);SDL_RenderSetViewport(renderer_,&frame);
                detailsVideo_.Draw(frame.w,frame.h);SDL_RenderSetViewport(renderer_,&old);
            }else{
                const auto message=!detailsVideoMessage_.empty()?detailsVideoMessage_:game.previewPath.empty()?std::string("No video assigned"):detailsVideoPending_?std::string("Loading video…"):std::string("Press Play to preview");
                UForceLines(message,678,281,415,2,6,25,ink);
            }
        }else if(!SceneImage(paths[index],frame,false)){
            DrawFittedText(renderer_,"No artwork assigned.",678,281,415,2,ink);
        }
        const int count=index==0?3:2;
        for(int col=0;col<count;++col){
            const int action=col==0?0:col==count-1?2:1;
            const auto rect=PageMediaButton(col,count);DrawDetailsButton(rect,detailsPanelFocus_&&detailsPanelRow_==action,accent);
            const std::string label=action==0?"Previous":action==2?"Next":detailsVideo_.Active()||detailsVideoPending_?"Stop":"Play";
            DrawText(renderer_,label,rect.x+rect.w/2,rect.y+8,2,ink,true);
        }
    }
    bool PageSecondarySettings() const{
        return PageControls() && (sourceManager_ || typeManager_ || typeText_ || controllersOpen_ || supportOpen_ || settingsCategory_>=4);
    }
    void DrawPageDetails(const GameEntry &game,Color accent){
        const auto &layout=SkinSpec().layout;
        const bool blue=detailsRow_==1&&!layout.launcherFrame.empty();
        const auto &frame=blue?layout.launcherFrame:layout.detailsFrame;
        const Color ink{13,22,17,255},white{249,250,248,255};
        FillRoundedRect(renderer_,{0,0,kWidth,kHeight},0,SwitchBackground());
        SceneImage(SkinSpec().root+"/"+frame,{0,0,kWidth,kHeight},false);
        if(!PageControls())DrawFittedText(renderer_,"Game Details",228,57,680,4,white);
        if(!SceneImage(game.coverPath,{228,142,81,63},true) && !SceneCoverImage(game,{228,142,81,63},true,3))
            SceneImage(game.backgroundPath,{228,142,81,63},true);
        PageText(game.name,323,146,775,.5825f,.60f,ink);
        PageText(PageSystemLabel(GameSystemLabel(game)),324,179,774,.464f,.483f,{52,71,60,255});
        for(int i=0;i<6;++i){
            auto row=PageTabRect(i);
            if(!PageSprite({i==detailsRow_?445:0,(blue?432:0)+i*72,445,row.h},row)){
                if(i==detailsRow_)FillRoundedRect(renderer_,row,8,{220,241,221,232});
                DrawDetailsIcon(i,{row.x+28,row.y,53,row.h},ink);
                DrawFittedText(renderer_,PageTabNames[i],322,row.y+12,320,3,ink);
            }
        }
        if(detailsRow_==0)DrawPageSynopsis(game,ink);
        else if(detailsRow_==1)DrawPageLauncher(game,ink);
        else if(detailsRow_==4)DrawPageMedia(game,accent,ink);
        else DrawPageInformation(game,ink);
        const std::string action=DetailsAction();
        if(PageControls() && (action=="TOGGLE FAVORITE" || (blue&&action=="SELECT LAUNCHER"))){
            PageSprite({blue?160:0,998,158,35},{916,620,158,35});
        }else DrawFittedText(renderer_,PageLabel(action),899,622,168,2,white,true);
        if(!PageControls()){
            DrawFittedText(renderer_,"+  Settings",223,622,230,2,white);
            DrawFittedText(renderer_,"Back  B",804,622,100,2,white);
            DrawFittedText(renderer_,"A",1078,622,31,2,white);
        }
    }
    bool PageDetailsTouch(int x,int y){
        SDL_Point pos{x,y};
        
        {
            for(int i=0;i<6;++i){const auto r=PageTabRect(i);if(!SDL_PointInRect(&pos,&r))continue;
                detailsPanelFocus_=false;detailsLauncherEditing_=false;detailsRow_=i;detailsPage_=0;detailsPanelRow_=0;
                return true;
            }
            if(y>=600 && y<680){
                if(x>=220 && x<380)DetailsInput(0,0,false,false,true);
                else if(x>=800 && x<896)DetailsInput(0,0,false,true,false);
                else if(x>=899 && x<1111)DetailsInput(0,0,true,false,false);
                return true;
            }
        }
        if(x<674 || x>=1105)return true;
        if(detailsRow_==0){
            if(y>=503 && y<558)DetailsInput(0,0,true,false,false);
            else if(y>=445 && y<503)detailsPage_+=x<886?-1:1;
            return true;
        }
        if(detailsRow_==1){
            if(y<257 || y>=257+51*DetailsGameRows())return true;
            const int row=(y-257)/51;
            if((y-257)%51>=48)return true;
            if(row==1&&detailsLauncherEditing_){ChangeGameLauncher(x<884?-1:1);return true;}
            detailsPanelFocus_=true;detailsPanelRow_=row;detailsLauncherEditing_=false;
            DetailsInput(0,0,true,false,false);return true;
        }
        
        if(detailsRow_==4){
            
            const int count=DetailsMediaIsVideo()?3:2;
            for(int column=0;column<count;++column){
                const auto rect=PageMediaButton(column,count);if(!SDL_PointInRect(&pos,&rect))continue;
                detailsPanelFocus_=true;detailsPanelRow_=column==0?0:column==count-1?2:1;
                DetailsInput(0,0,true,false,false);break;
            }
        }else if((detailsRow_==2 || detailsRow_==3 || detailsRow_==5) && y>=259 && y<561)detailsPage_+=x<886?-1:1;
        return true;
    }

    SDL_Texture *pageSurface_=nullptr,*outgoingPage_=nullptr;
    int currentPage_=-1,pageDirection_=1;
    float pageTravel_=1.f;
    std::string pageSkin_,currentFrame_,outgoingFrame_;
    std::string PageFramePath(int page) const {
        const auto &layout=SkinSpec().layout;
        std::string image;
        if(page==4)image=layout.settingsFrame;
        else if(page==2 || page==3)image=page==3 && !layout.launcherFrame.empty()?layout.launcherFrame:layout.detailsFrame;
        else{
            const auto &nodes=SceneNodes();
            if(!nodes.empty() && nodes.front().kind=="image" && nodes.front().w==kWidth && nodes.front().h==kHeight &&
               nodes.front().source.ends_with(".png"))image=nodes.front().source;
        }
        return image.empty()?std::string{}:SkinSpec().root+"/"+image;
    }
    void ReleasePageSurfaces(){
        if(pageSurface_)SDL_DestroyTexture(pageSurface_);
        if(outgoingPage_)SDL_DestroyTexture(outgoingPage_);
        pageSurface_=outgoingPage_=nullptr;currentPage_=-1;pageTravel_=1;pageSkin_.clear();
    }
    SDL_Texture *BeginPageComposition(float delta){
        if(!SceneSkin() || !SkinSpec().layout.pageSlideMs || !preferences_.backgroundMotion){
            if(!pageSkin_.empty())ReleasePageSurfaces();
            return nullptr;
        }
        if(pageSkin_!=SkinSpec().id){
            ReleasePageSurfaces();pageSkin_=SkinSpec().id;
            pageSurface_=SDL_CreateTexture(renderer_,SDL_PIXELFORMAT_RGBA8888,SDL_TEXTUREACCESS_TARGET,kWidth,kHeight);
            outgoingPage_=SDL_CreateTexture(renderer_,SDL_PIXELFORMAT_RGBA8888,SDL_TEXTUREACCESS_TARGET,kWidth/2,kHeight/2);
        }
        if(!pageSurface_ || !outgoingPage_)return nullptr;
        const auto &layout=SkinSpec().layout;
        const bool separateLauncher=detailsRow_==1 && !layout.launcherFrame.empty() && layout.launcherFrame!=layout.detailsFrame;
        const int page=settings_?4:details_?(separateLauncher?3:2):InSystemView()?0:1;
        if(page!=currentPage_){
            outgoingFrame_=currentFrame_;
            currentFrame_=PageFramePath(page);
        }
        if(currentPage_>=0 && page!=currentPage_){
            if(SDL_SetRenderTarget(renderer_,outgoingPage_)==0){
                SDL_RenderCopy(renderer_,pageSurface_,nullptr,nullptr);
                pageTravel_=0;pageDirection_=page>currentPage_?1:-1;
            }
        }
        currentPage_=page;
        pageTravel_=std::min(1.f,pageTravel_+std::max(0.f,delta)*1000.f/SkinSpec().layout.pageSlideMs);
        return pageSurface_;
    }
    void PresentComposedPage(){
        SDL_SetRenderTarget(renderer_,nullptr);
        if(pageTravel_>=1){SDL_RenderCopy(renderer_,pageSurface_,nullptr,nullptr);return;}
        const float progress=SmoothFade(pageTravel_);
        const int shift=int((1.f-progress)*kWidth)*pageDirection_;
        const SDL_Rect incoming{shift,0,kWidth,kHeight};
        const Uint8 light=Uint8(255-66*progress);
        SDL_SetTextureColorMod(outgoingPage_,light,light,light);
        SDL_RenderCopy(renderer_,outgoingPage_,nullptr,nullptr);
        SDL_SetTextureColorMod(outgoingPage_,255,255,255);
        if(!outgoingFrame_.empty())SceneImage(outgoingFrame_,{0,0,kWidth,kHeight},false,int(255*SmoothFade(std::min(1.f,pageTravel_/.18f))));
        // The blade arrives first. Its menu resolves only as the leaf seats.
        const bool plain=!currentFrame_.empty() && SceneImage(currentFrame_,incoming,false);
        if(plain){
            SDL_SetTextureBlendMode(pageSurface_,SDL_BLENDMODE_BLEND);
            SDL_SetTextureAlphaMod(pageSurface_,Uint8(255*SmoothFade(std::clamp((pageTravel_-.68f)/.32f,0.f,1.f))));
        }
        SDL_RenderCopy(renderer_,pageSurface_,nullptr,&incoming);
        if(plain){SDL_SetTextureAlphaMod(pageSurface_,255);SDL_SetTextureBlendMode(pageSurface_,SDL_BLENDMODE_NONE);}
    }
#ifdef UFLOW_HOST_PREVIEW
public:
    bool CheckLegacyPages(const std::string &output){
        if(!VisualPreview("library"))return false;
        videoTest_=true;
        for(const char *id:{"pixel","glass","switch-light","switch-dark","uforce","afterglow","the-collection","system-select","archive"}){
            const std::string name=id;
            const auto dir=(name=="pixel" || name=="glass")?"/project/app/content/skins/":"/project/skins/";
            Skin::Definition skin;if(!Skin::Read(dir+name,name,skin))return false;
            skins_.push_back(skin);preferences_.skin=skin.engine;preferences_.skinId=name;
            openedSystemSkin_=name;preferences_.usePreviews=false;
            if(FramedDetails() || FramedSettings() || SkinSpec().layout.pageSlideMs)return false;
            auto capture=[&](const char *page){
                for(int i=0;i<24;++i)Render(1.f/30);
                return Render(0,output+"-"+name+"-"+page+".png");
            };
            if(!capture("library"))return false;
            ToggleDetails();detailsRow_=1;detailsPanelFocus_=true;detailsPanelRow_=1;
            if(!capture("launcher") || std::string(DetailsAction())!="SELECT LAUNCHER")return false;
            DetailsInput(0,0,true,false,false);if(!detailsLauncherEditing_||ConsumeDetailsLaunch())return false;
            DetailsInput(0,0,false,true,false);DetailsInput(-1,0,false,false,false);DetailsInput(0,1,false,false,false);
            if(detailsRow_!=2 || !capture("stats") || ConsumeDetailsLaunch())return false;
            DetailsInput(0,0,false,false,true);if(!settings_||!capture("settings")||pageSurface_)return false;
            ToggleSettings();
        }
        SDL_Log("PASS legacy library, launcher, saves and settings on all nine existing skins");return true;
    }
    bool CheckFramedPages(const std::string &output){
        const auto fail=[](int at){SDL_Log("Framed page check failed at %d",at);return false;};
        if(!VisualPreview("library"))return fail(__LINE__);
        videoTest_=true;
        Skin::Definition skin;
        if(!Skin::Read("/project/skins/blades","blades",skin))return fail(__LINE__);
        skins_.push_back(skin);preferences_.skin=skin.engine;preferences_.skinId=skin.id;
        preferences_.usePreviews=false;preferences_.backgroundMotion=true;preferences_.systemArtworkDirectory="/fixture/System Artwork";
        libraryTabs_={"nes","snes","n64","gba"};tab_=1;preferences_.coverType=CoverPresentation::Box;
        const char *titles[]={"Super Mario World","Super Metroid","Super Mario Kart","Donkey Kong Country"};
        games_.resize(4);visible_={0,1,2,3};selected_=0;visualSelected_=0;
        for(int i=0;i<4;++i){
            auto &g=games_[i];g.name=titles[i];g.publisher="Nintendo";g.libraryId=g.mediaLibraryId="snes";
            g.platform=Platform::Files;g.navigationLibraryId="snes";g.absolutePath="/roms/"+g.name+".sfc";g.vcSystem.clear();
            g.physicalMediaPath.clear();g.logoPath.clear();g.cartridgeLabelPath=i==0?"/fixture/cart-label.png":"";
            g.coverPath=i==0?"/fixture/cover.png":"";g.fullCoverPath.clear();g.defaultSleevePath.clear();
            g.backgroundPath=i==0?"/fixture/screen.png":"";g.description=i==0?"Explore Dinosaur Land with Mario and Yoshi.":"";
        }
        auto settle=[&](const char *state){
            for(int i=0;i<24;++i)Render(1.f/30);
            return Render(0,output+"-"+state+".png");
        };
        if(!settle("systems") || !SceneNavigate(0,0,true,false) || InSystemView())return fail(__LINE__);
        if(!Render(.12f,output+"-turn.png") || pageTravel_<=0 || pageTravel_>=1 || !settle("games"))return fail(__LINE__);
        const char *coverScreens[]={"cover-box","cover-logo","cover-media","cover-thumbnails"};
        for(int type=0;type<CoverPresentation::TypeCount;++type){
            if(ViewType()!=type || !settle(coverScreens[type]))return fail(__LINE__);
            ToggleSettings();SettingsChangeCategory(3-settingsCategory_);settingsRow_=1;
            const auto tint=SwitchAccent();
            if(tint.r!=skin.pageAccent[0] || tint.g!=skin.pageAccent[1] || tint.b!=skin.pageAccent[2])return fail(__LINE__);
            SettingsAdjust(1);ToggleSettings();
        }
        if(!settle("games") || ViewType()!=CoverPresentation::Box)return fail(__LINE__);
        ToggleDetails();if(!Render(.05f) || pageTravel_>=1 || !settle("details"))return fail(__LINE__);
        // Moving the selection through the six sections of this shared frame never starts a slide.
        for(int row=1;row<=6;++row){
            DetailsInput(0,1,false,false,false);
            if(detailsRow_!=row%6 || !Render(.016f) || currentPage_!=2 || pageTravel_!=1.f)return fail(__LINE__);
        }
        const auto play=PageTabRect(1),stats=PageTabRect(2);
        DetailsTouch(play.x+16,play.y+18,0);if(detailsRow_!=1 || ConsumeDetailsLaunch() || !Render(.016f) || pageTravel_!=1.f)return fail(__LINE__);
        DetailsInput(1,0,false,false,false);DetailsInput(0,1,false,false,false);
        if(detailsPanelRow_!=1 || !settle("launcher"))return fail(__LINE__);
        DetailsTouch(986,329,0);if(!detailsLauncherEditing_||ConsumeDetailsLaunch())return fail(__LINE__);
        DetailsInput(0,0,false,true,false);DetailsInput(0,-1,false,false,false);DetailsInput(0,0,true,false,false);
        if(!ConsumeDetailsLaunch())return fail(__LINE__);
        DetailsTouch(790,279,0);if(!ConsumeDetailsLaunch())return fail(__LINE__);
        DetailsTouch(stats.x+16,stats.y+18,0);if(detailsRow_!=2||ConsumeDetailsLaunch()||!settle("stats"))return fail(__LINE__);
        DetailsInput(0,0,false,false,true);if(!settings_||!settle("settings"))return fail(__LINE__);
        ToggleSettings();if(!details_)ToggleDetails();
        for(int i=0;i<24;++i)Render(1.f/30);
        auto synopsis=PageTabRect(0);DetailsTouch(synopsis.x+20,synopsis.y+20,0);
        const bool favorite=games_[visible_[selected_]].favorite;
        DetailsTouch(917,530,0);
        if(games_[visible_[selected_]].favorite==favorite)return fail(__LINE__);
        DetailsTouch(917,530,0);
        if(games_[visible_[selected_]].favorite!=favorite)return fail(__LINE__);
        preferences_.backgroundMotion=false;Render(0);if(pageSurface_)return fail(__LINE__);
        SDL_Log("PASS framed pages, transition, touch, launch, launcher editing, saves, favorite and motion off");return true;
    }
private:
#endif
