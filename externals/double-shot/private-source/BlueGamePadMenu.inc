// Private C5 UI; included after the existing connection and NFC helpers.
void CheckInstallerOnlyCountry(View& v);
bool BlueVisible(const View& v){return v.blue_mode&&!v.amiibo_open&&!v.panel&&(v.blue_open||v.setup||!v.linked);}
void OpenBlueMenu(View& v,unsigned page){
    v.blue_autoresume=false;v.blue_latched=true;
    FinishPhysicalEdit(v,true);v.blue_open=true;v.blue_page=page;v.setup=false;v.panel=false;
    v.overlay_open=true;v.amiibo_open=false;v.selected=-1;v.physical_rumble_page=false;
    v.home_until=0;EndTouch(v,true);Layout(v);v.Changed();
}
void SelectBlueHost(View& v,unsigned i,bool automatic=false){
    const bool keepMenu=automatic&&v.blue_latched;
    const auto endpoint=doubleshot::desktop::Read(i);
    if(!endpoint){v.Status(std::wstring(L"Open the private ")+doubleshot::desktop::Names[i]+L" build to connect.");return;}
    v.blue_selected=int(i);v.blue_endpoint=endpoint;
    SelectHostTab(v,i);
    // The selected platform controls the menu even before authentication finishes.
    v.azahar=i>0;v.melonds=i==2;v.nfc_categories=true;
    v.sky_slots_open=v.infinity_grid=v.dimensions_grid=false;v.dimensions_moving=-1;
    if(i==1&&v.nfc_family==nfc::Family::Infinity&&v.nfc_slots[2]!=0&&v.nfc_slots[2]!=3)v.nfc_slots[2]=0;
    SetWindowTextA(v.address_field,doubleshot::desktop::Addresses[i]);
    SetWindowTextA(v.code_field,endpoint->code.c_str());
    StartLink(v); // Authentication still has to succeed before this is saved.
    v.blue_open=true;v.overlay_open=true;v.blue_page=0;v.blue_autoresume=!keepMenu;
    v.blue_latched=keepMenu;v.Changed();
}
void MaintainBlueMenu(View& v){
    if(!v.blue_mode)return;
    const auto now=GetTickCount64();if(now<v.blue_poll)return;v.blue_poll=now+500;
    int newest=-1;std::uint64_t serial=0;bool changed=false;
    for(unsigned i=0;i<3;++i){
        const auto e=doubleshot::desktop::Read(i);
        if(e&&(!v.blue_hosts[i]||*e!=*v.blue_hosts[i]))changed=true;
        v.blue_hosts[i]=e;
        if(e&&(newest<0||e->serial>serial)){newest=int(i);serial=e->serial;}
    }
    if(v.blue_lifetime.Close(doubleshot::desktop::AnyApplication(),now)){
        v.blue_usb_paused=true;
        v.Status(L"All private emulators closed; releasing GamePad USB.");
        PostMessageW(v.window,WM_CLOSE,0,0);return;
    }
    const bool activeGone=v.blue_selected>=0&&!v.blue_hosts[unsigned(v.blue_selected)];
    if(newest>=0&&(changed||v.blue_selected<0||activeGone))SelectBlueHost(v,unsigned(newest),true);
    else if(activeGone){
        {std::lock_guard guard(v.mutex);v.ip.clear();v.code.clear();++v.connection;v.pixels.reset();}
        v.linked=false;v.blue_selected=-1;v.blue_endpoint.reset();OpenBlueMenu(v);
        v.Status(L"Emulator closed. Open a private emulator to connect automatically.");
    }
    if(!v.output.Enabled()&&!v.blue_fixture&&!v.blue_usb_paused){
        const auto ports=doubleshot::device::NativePorts();
        std::wstring remembered;std::wifstream pref(doubleshot::desktop::Root()/L"native-adapter.txt");std::getline(pref,remembered);
        const auto chosen=doubleshot::device::SelectNativeAdapter(ports,remembered);
        if(chosen&&v.output.Start(ports[*chosen].name,doubleshot::device::ExecutableDirectory())){
            v.mic_enabled=false;v.camera_enabled=false;
            SetPropW(v.window,L"DoubleShotPhysicalOutput",reinterpret_cast<HANDLE>(1));
        }
    }
    if(v.output.Enabled()&&!v.output.Simulated()&&
       (v.output.Read().capabilities&doubleshot::device::AdapterIdentified)){
        const auto identity=v.output.AdapterIdentity();
        std::wstring saved;std::wifstream current(doubleshot::desktop::Root()/L"native-adapter.txt");std::getline(current,saved);
        if(!identity.empty()&&identity!=saved){
            std::wofstream save(doubleshot::desktop::Root()/L"native-adapter.txt");save<<identity;
        }
    }
    if(v.blue_autoresume&&v.linked&&!v.setup){
        bool frame=false;{std::lock_guard guard(v.mutex);frame=bool(v.pixels)||(v.native_yuv_generation==v.connection&&bool(v.native_yuv));}
        if(frame){v.blue_autoresume=false;v.blue_open=false;v.overlay_open=false;Layout(v);}
    }
    static std::uint64_t nextLog=0;
    if(now>=nextLog){
        nextLog=now+2000;const auto sample=v.output.Read();std::ostringstream log;
        const std::wstring label=doubleshot::build::Label;
        log<<"build="<<std::string(label.begin(),label.end())<<"\nreceiver="<<doubleshot::device::ExecutableDirectory().string()
            <<"\ninput_source=ESP32-C5 direct (no virtual controller fallback)\nhost="<<v.blue_selected
            <<"\napplication_live="<<doubleshot::desktop::AnyApplication()<<"\nlinked="<<v.linked<<"\nusb_worker="<<v.output.Enabled()<<"\nusb_state="<<unsigned(sample.state)
            <<"\nfresh_input="<<bool(sample.stamp)<<"\nraw_home_presses="<<v.physical_home_presses
            <<"\nautomatic_capture_mask="<<v.automatic_capture_mask<<"\nusb_capabilities="<<sample.capabilities
            <<"\nnative_home_releases="<<v.physical_native_home<<"\ndoubleshot_menu_holds="<<v.physical_menu_holds
            <<"\nmoving_gyro_samples="<<v.physical_motion_samples<<"\nfigure_capabilities="<<v.figure_write_caps
            <<"\ncountry_code="<<sample.country<<"\ncountry_configured="<<sample.countryConfigured<<"\ncountry_error="<<sample.countryError<<"\nstatus="<<sample.status<<"\n";
        const auto& bias=v.physical_neutral.Bias();log<<"motion_neutral_calibrated="<<v.physical_neutral.Ready()<<"\ngyro_bias="<<bias[0]<<','<<bias[1]<<','<<bias[2]<<"\n";
        const auto physical=doubleshot::device::PhysicalMotion::Decode(sample.raw);
        log<<"motion_mapping=physical ZXY -> canonical XYZ\nraw_accel_g="<<physical.accel[0]<<','<<physical.accel[1]<<','<<physical.accel[2]
           <<"\nraw_gyro_rad_s="<<physical.gyro[0]<<','<<physical.gyro[1]<<','<<physical.gyro[2]
           <<"\ncorrected_gyro_rad_s="<<v.pad_state.motion.gyro[0]<<','<<v.pad_state.motion.gyro[1]<<','<<v.pad_state.motion.gyro[2]<<"\n";
        const auto text=log.str();doubleshot::desktop::AtomicWrite(doubleshot::device::ExecutableDirectory()/L"GamePad-session.txt",text.data(),text.size());
    }
    v.Changed();
}
void DrawBlueMenu(View& v,HDC dc){
    namespace m=doubleshot::menu;
    Gloss(dc,{0,0,854,480},RGB(8,77,151),RGB(4,32,86));
    const auto font=CreateFontW(-20,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    const auto old=SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
    const auto text=[&](RECT r,const std::wstring& value,COLORREF color=RGB(233,247,255)){PutText(dc,r,value,color);};
    const auto rect=[](m::Rect r){return RECT{r.left,r.top,r.right,r.bottom};};
    const auto button=[&](m::Rect area,const std::wstring& label,bool selected=false){
        auto r=rect(area);Gloss(dc,r,selected?RGB(48,164,233):RGB(19,109,183),selected?RGB(23,114,198):RGB(11,73,145));
        const auto pen=CreatePen(PS_SOLID,selected?3:1,selected?RGB(174,235,255):RGB(72,155,220));
        const auto op=SelectObject(dc,pen),ob=SelectObject(dc,GetStockObject(NULL_BRUSH));RoundRect(dc,r.left,r.top,r.right,r.bottom,16,16);
        SelectObject(dc,ob);SelectObject(dc,op);DeleteObject(pen);r.left+=14;r.right-=10;text(r,label);
    };
    text({24,16,670,57},v.blue_page==1?L"Double Shot  /  NFC folders":v.blue_page==2?L"Double Shot  /  Pair GamePad":L"Double Shot  /  GamePad");
    const auto sample=v.output.Read();
    if(sample.state==doubleshot::device::State::Streaming||sample.state==doubleshot::device::State::Ready)
        text({24,65,830,105},L"Press HOME for Wii U Menu, Hold 3 second for DoubleShot",RGB(168,221,255));
    if(v.blue_page==1){
        button(m::Back,L"Back");
        for(unsigned i=0;i<4;++i){
            auto area=m::FolderRows[i];button(area,L"");
            auto label=rect(area);label.left+=14;label.bottom=label.top+30;
            text(label,std::wstring(NfcNames[i])+L"   -   Choose folder on PC");
            auto row=rect(area);row.top+=30;row.left+=14;
            text(row,v.nfc_folders[i].empty()?L"No folder selected":v.nfc_folders[i].wstring(),RGB(168,221,255));
        }
        text({24,434,830,470},L"Files stay on this PC. Each folder is saved for future sessions.",RGB(168,221,255));
    }else if(v.blue_page==2){
        button(m::Back,L"Menu");
        text({24,119,830,164},L"Turn on the GamePad and press its red SYNC button.");
        text({24,166,830,205},L"Enter these symbols on the GamePad, from left to right:");
        if(sample.state==doubleshot::device::State::Pairing&&sample.code<256){
            constexpr std::array symbols{L"\u2660  Spade",L"\u2665  Heart",L"\u2666  Diamond",L"\u2663  Club"};
            for(unsigned i=0;i<4;++i){const m::Rect cell{24+204L*i,226,216+204L*i,300};button(cell,symbols[(sample.code>>(6-2*i))&3]);}
        }else text({24,226,830,300},sample.state==doubleshot::device::State::Ready||sample.state==doubleshot::device::State::Streaming?
            L"GamePad connected. Choose Menu to continue.":L"Waiting for pairing. Choose Pair again if you synced back to the Wii U.");
        button(m::Pair,L"Pair again");button(m::Reconnect,L"Choose USB adapter");
        text({24,434,830,470},L"Pair again replaces the C5's saved GamePad association.",RGB(168,221,255));
    }else{
        for(unsigned i=0;i<3;++i){
            button(m::Hosts[i],doubleshot::desktop::Names[i],v.blue_selected==int(i));
            auto row=rect(m::Hosts[i]);row.top+=44;row.left+=14;
            text(row,v.blue_selected==int(i)&&v.linked?L"Connected":v.blue_hosts[i]?L"Open - tap to connect":L"Emulator closed",RGB(168,221,255));
        }
        button(m::Nfc,L"NFC / digital figures");button(m::Folders,L"NFC file folders on PC");
        button(m::Controls,L"Controls");
        const auto accessory=[&](m::Rect area,const wchar_t* title,unsigned capability,unsigned bit){
            button(area,L"");auto label=rect(area);label.left+=14;label.bottom=label.top+26;text(label,title);
            auto state=rect(area);state.left+=14;state.top+=26;
            text(state,!(sample.capabilities&capability)?L"Unavailable":(v.automatic_capture_mask&bit)?L"In use":L"Available",RGB(168,221,255));
        };
        accessory(m::Mic,L"Microphone",doubleshot::device::Microphone,1);
        accessory(m::Camera,L"Camera",doubleshot::device::CameraEncoded,2);button(m::Rumble,L"Rumble");
        button(m::Reconnect,L"Reconnect");button(m::Pair,L"Pair GamePad");button(m::Resume,L"Return to game");
    }
    SelectObject(dc,old);DeleteObject(font);
}
bool BlueMenuPointer(View& v,POINT p,bool start){
    if(!BlueVisible(v))return false;
    if(!start)return true;
    namespace m=doubleshot::menu;
    const auto has=[&](m::Rect r){return r.Has(p.x,p.y);};
    if(v.blue_page&&has(m::Back)){OpenBlueMenu(v);return true;}
    if(v.blue_page==1){
        for(unsigned i=0;i<4;++i)if(has(m::FolderRows[i])){
            PickAmiiboFolder(v,nfc::Family(i));
        }
        return true;
    }
    if(v.blue_page==2){
        if(has(m::Pair)){
            if(v.output.Read().state!=doubleshot::device::State::Pairing){
                UCHAR code{};if(BCryptGenRandom(nullptr,&code,1,BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0&&v.output.PairNew(code))
                    v.Status(L"Starting new GamePad pairing; wait for the symbols.");
                else v.Status(L"Connect the C5 adapter first, then choose Pair again.");
            }
        }else if(has(m::Reconnect))SendMessageW(v.window,WM_COMMAND,PhysicalGamePad,0);
        return true;
    }
    for(unsigned i=0;i<3;++i)if(has(m::Hosts[i])){SelectBlueHost(v,i);return true;}
    if(has(m::Folders))OpenBlueMenu(v,1);
    else if(has(m::Pair))OpenBlueMenu(v,2);
    else if(has(m::Reconnect)){
        if(!v.output.Enabled())SendMessageW(v.window,WM_COMMAND,PhysicalGamePad,0);
        else if(v.blue_selected>=0)SelectBlueHost(v,unsigned(v.blue_selected));
    }else if(has(m::Nfc)){
        v.blue_open=false;v.setup=false;v.overlay_open=false;v.amiibo_open=true;v.nfc_paths=false;
        v.nfc_categories=true;v.amiibo_row=-1;Layout(v);
    }else if(has(m::Controls)){v.blue_open=false;SendMessageW(v.window,WM_COMMAND,ShowControls,0);}
    else if(has(m::Mic))v.Status(L"The GamePad microphone is available automatically when the game samples it.");
    else if(has(m::Camera))v.Status(L"The GamePad camera is available automatically when the game requests it.");
    else if(has(m::Rumble))SendMessageW(v.window,WM_COMMAND,RumbleStrength,0);
    else if(has(m::Resume)&&v.linked){v.blue_latched=false;v.blue_open=false;v.setup=false;v.overlay_open=false;v.amiibo_open=false;Layout(v);}
    EndTouch(v,true);v.Changed();return true;
}
void WritePhysicalTestReport(View& v,const std::filesystem::path& path);
void WritePhysicalTestRecord(View& v,std::ostream& out);
void BlueMenuSelfTest(View& v,const std::filesystem::path& directory){
    std::filesystem::create_directories(directory);
    SetEnvironmentVariableW(L"DOUBLE_SHOT_PRIVATE_ROOT",directory.c_str());
    SetWindowPos(v.window,nullptr,0,0,854,480,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    v.blue_mode=true;OpenBlueMenu(v);v.linked=true;
    // GamePad pages never expose the receiver's top-level PC window, even when
    // a startup/setup wake or an ordinary ShowWindow requests it.
    ShowWindow(v.window,SW_SHOW);
    if(IsWindowVisible(v.window))throw std::runtime_error("GamePad menu appeared on the PC");
    SendMessageW(v.window,doubleshot::menu::WakeMessage,1,0);
    ShowWindow(v.window,SW_SHOW);
    if(IsWindowVisible(v.window))throw std::runtime_error("GamePad setup wake appeared on the PC");
    v.blue_mode=false;ShowWindow(v.window,SW_SHOW);
    if(!IsWindowVisible(v.window))throw std::runtime_error("Handheld PC window was hidden by GamePad policy");
    ShowWindow(v.window,SW_HIDE);v.blue_mode=true;OpenBlueMenu(v);v.linked=true;
    const auto tap=[&](doubleshot::menu::Rect r){
        if(!BlueMenuPointer(v,{(r.left+r.right)/2,(r.top+r.bottom)/2},true))throw std::runtime_error("Blue menu touch was not consumed");
    };
    constexpr auto key="AF4EB1C928D7459810ADB57EE6DCA112";
    for(unsigned i=0;i<3;++i){
        doubleshot::desktop::Publish(i,key);
        if(!doubleshot::desktop::Read(i))throw std::runtime_error("Live DPAPI host registration not found");
        tap(doubleshot::menu::Hosts[i]);
        if(v.host_tab!=i||v.ip!=doubleshot::desktop::Addresses[i]||v.code!=key||!v.saved_hosts[i].ip.empty())
            throw std::runtime_error("Blue host switch failed or trusted a host before authentication");
    }
    OpenBlueMenu(v);tap(doubleshot::menu::Folders);
    if(v.blue_page!=1)throw std::runtime_error("NFC folder page did not open");
    v.nfc_folders[0]=directory/L"amiibo";v.nfc_folders[1]=directory/L"Skylanders";
    v.nfc_folders[2]=directory/L"Disney Infinity";v.nfc_folders[3]=directory/L"LEGO Dimensions";
    const auto capture=[&](const wchar_t* name,bool portal=false){
        Canvas canvas;const auto screen=GetDC(nullptr);const bool ok=canvas.Prepare(screen,854,480);ReleaseDC(nullptr,screen);
        if(!ok)throw std::runtime_error("Blue preview canvas failed");
        if(portal){Gloss(canvas.dc,{0,0,854,480},RGB(8,77,151),RGB(4,32,86));PaintOverlay(v,canvas.dc,{0,0,854,480},L"");}
        else DrawBlueMenu(v,canvas.dc);
        BITMAPINFO info{};info.bmiHeader={sizeof(BITMAPINFOHEADER),854,-480,1,32,BI_RGB};
        std::vector<std::uint32_t> pixels(854*480);
        SelectObject(canvas.dc,canvas.old);const auto lines=GetDIBits(canvas.dc,canvas.bitmap,0,480,pixels.data(),&info,DIB_RGB_COLORS);SelectObject(canvas.dc,canvas.bitmap);
        if(lines!=480)throw std::runtime_error("Blue preview capture failed");
        BITMAPFILEHEADER header{};header.bfType=0x4d42;header.bfOffBits=sizeof(header)+sizeof(info.bmiHeader);header.bfSize=DWORD(header.bfOffBits+pixels.size()*4);
        std::ofstream f(directory/name,std::ios::binary);f.write(reinterpret_cast<char*>(&header),sizeof(header));f.write(reinterpret_cast<char*>(&info.bmiHeader),sizeof(info.bmiHeader));f.write(reinterpret_cast<char*>(pixels.data()),std::streamsize(pixels.size()*4));
    };
    capture(L"blue-folders.bmp");OpenBlueMenu(v);capture(L"blue-menu.bmp");
    tap(doubleshot::menu::Pair);if(v.blue_page!=2)throw std::runtime_error("Pairing page did not open");capture(L"blue-pairing.bmp");
    tap({24,314,830,365});if(v.blue_page!=2)throw std::runtime_error("Former country target still changes emulator setup");
    tap(doubleshot::menu::Back);OpenBlueMenu(v);
    OpenBlueMenu(v);tap(doubleshot::menu::Nfc);
    if(!v.amiibo_open||!v.nfc_categories||v.nfc_paths)throw std::runtime_error("Digital figure browser did not open");
    SelectBlueHost(v,0);if(v.azahar||v.melonds||v.SkySlotCount()!=16)throw std::runtime_error("Cemu portal menu profile failed");
    v.nfc_family=nfc::Family::Infinity;v.nfc_slots[2]=8;SelectBlueHost(v,1);
    if(!v.azahar||v.melonds||v.nfc_slots[2]!=0||!v.nfc_categories||v.SkySlotCount()!=16)
        throw std::runtime_error("Azahar two-position portal menu profile failed");
    v.blue_open=false;v.overlay_open=false;v.amiibo_open=true;v.nfc_categories=true;
    const auto pick=OverlayAreas(v.window,InputBounds(v));
    OverlayPress(v,{pick.picker.left+pick.inset+5,pick.pickerTitle.bottom+3*pick.rowHeight+pick.rowHeight/2});
    if(!v.nfc_categories)throw std::runtime_error("Azahar allowed LEGO Dimensions");
    v.nfc_categories=false;v.nfc_family=nfc::Family::Infinity;v.infinity_grid=true;capture(L"azahar-infinity.bmp",true);
    v.nfc_family=nfc::Family::Skylanders;v.infinity_grid=false;v.sky_slots_open=true;capture(L"skylanders-slots.bmp",true);
    SelectBlueHost(v,0);if(v.azahar||v.melonds)throw std::runtime_error("Wii U portal layout was not restored");
    if(v.nfc_folders[3]!=directory/L"LEGO Dimensions")throw std::runtime_error("Host switching lost saved NFC folder");
    const auto tree=directory/L"nfc-tree";std::filesystem::create_directories(tree/L"Mario"/L"Series");
    const auto fixtureFile=[&](const auto& path){std::array<char,540> blank{};std::ofstream file(path,std::ios::binary);file.write(blank.data(),blank.size());};
    fixtureFile(tree/L"root.bin");fixtureFile(tree/L"Mario"/L"mario.bin");fixtureFile(tree/L"Mario"/L"Series"/L"peach.bin");
    v.nfc_family=nfc::Family::Amiibo;v.nfc_folders[0]=tree;v.nfc_browser_dirs[0].clear();LoadAmiiboList(v);
    if(v.amiibo_files.size()!=2||v.amiibo_kinds[0]!=1||v.amiibo_files[0].filename()!=L"Mario")throw std::runtime_error("NFC root did not show folders first");
    ScanAmiibo(v,0);if(v.amiibo_files.size()!=3||v.amiibo_kinds[0]!=2||v.amiibo_kinds[1]!=1)throw std::runtime_error("NFC nested folder/up navigation failed");
    v.blue_open=false;v.overlay_open=false;v.amiibo_open=true;v.nfc_categories=false;v.sky_slots_open=v.infinity_grid=v.dimensions_grid=false;capture(L"nfc-folders.bmp",true);
    ScanAmiibo(v,1);if(v.amiibo_files.size()!=2||v.amiibo_files[1].filename()!=L"peach.bin")throw std::runtime_error("NFC second-level folder failed");
    ScanAmiibo(v,0);ScanAmiibo(v,0);if(v.nfc_browser_dirs[0]!=std::filesystem::weakly_canonical(tree))throw std::runtime_error("NFC Up failed to return to root");
    OpenBlueMenu(v);v.mic_enabled=false;v.camera_enabled=false;
    tap(doubleshot::menu::Mic);tap(doubleshot::menu::Camera);
    if(v.mic_enabled||v.camera_enabled)throw std::runtime_error("Automatic accessory status still acts as an on/off toggle");
    OpenBlueMenu(v);v.linked=true;tap(doubleshot::menu::Resume);
    if(v.blue_open||v.overlay_open||v.setup)throw std::runtime_error("Return to game did not release input");
    if(!v.output.Start(L"SIMULATE",doubleshot::device::ExecutableDirectory()))throw std::runtime_error("Physical shortcut fixture worker did not start");
    CheckInstallerOnlyCountry(v);
    v.blue_open=false;v.overlay_open=false;v.blue_latched=false;v.setup=false;v.panel=false;v.linked=true;v.home_until=0;
    std::array<std::uint8_t,128> raw{};
    for(unsigned i=0;i<4;++i){raw[6+2*i]=2;raw[7+2*i]=8;}
    auto clock=doubleshot::device::Now();
    const auto feed=[&]{if(!v.output.TestInput(raw))throw std::runtime_error("Physical shortcut fixture input failed");UpdateControls(v,clock);clock+=16'000;};
    raw[3]=2;feed();if(v.blue_open||v.home_until)throw std::runtime_error("HOME forwarded before release");
    raw[3]=0;feed();if(v.blue_open||!v.home_until)throw std::runtime_error("HOME did not retain native action");
    const auto saveReport=[&](const wchar_t* name){WritePhysicalTestReport(v,directory/name);};
    saveReport(L"physical-home.bin");v.home_until=0;
    raw[80]=0x20;feed();raw[80]=0;feed();if(v.blue_open||v.home_until)throw std::runtime_error("TV was not left to the device");
    raw[3]=2;for(unsigned i=0;i<188;++i)feed();
    if(v.blue_open)throw std::runtime_error("HOME opened the menu before three seconds");
    feed();raw[3]=0;feed();
    if(!BlueVisible(v)||!v.blue_latched||v.home_until)throw std::runtime_error("Three-second HOME did not exclusively latch the blue menu");
    {std::lock_guard lock(v.mutex);v.pixels=std::make_shared<std::vector<std::uint32_t>>(854*480,0x00112233);}
    SelectBlueHost(v,2,true);v.linked=true;v.blue_poll=0;MaintainBlueMenu(v);
    if(!v.blue_latched||!v.blue_open||v.blue_autoresume)throw std::runtime_error("New game frames or automatic reconnect dismissed the menu");
    raw[3]=0;feed();feed();
    if(!v.blue_open||v.home_until)throw std::runtime_error("HOME release dismissed a latched menu");
    v.linked=true;tap(doubleshot::menu::Resume);
    if(v.blue_open||v.blue_latched)throw std::runtime_error("Return to game did not release the HOME menu");
    SelectBlueHost(v,2,true);v.linked=true;v.blue_poll=0;MaintainBlueMenu(v);
    if(v.blue_open||v.blue_latched)throw std::runtime_error("Automatic game startup stayed on an unrequested menu");
    raw[3]=2;feed();raw[3]=0;feed();
    if(v.blue_open||!v.home_until)throw std::runtime_error("Single HOME no longer reaches native HOME");
    v.home_until=0;v.azahar=false;v.melonds=false;v.motion_enabled=true;
    raw[15]=0x40;raw[16]=0x1f; // Physical packet Z -> canonical +1 g Z
    raw[24]=0xa0;raw[25]=0x25;raw[26]=0; // Physical pitch -> canonical +X
    raw[27]=0xa0;raw[28]=0x25;raw[29]=0; // Physical yaw -> canonical -Y
    feed();saveReport(L"physical-motion.bin");
    if(!v.pad_state.sensor_sample||v.pad_state.motion.gyro[0]<1||v.pad_state.motion.gyro[1]>-1)
        throw std::runtime_error("Raw signed physical IMU decoding failed");
    {
        // Physical packet traces based on independent SDL/Vanilla axis definitions.
        // Each record is LE axis, float signed radians/sec, followed by 128-byte
        // reports at 120 Hz. Cover +/-90 degrees, a slow yaw, and five seconds still.
        std::ofstream traces(directory/L"physical-motion-traces.bin",std::ios::binary);
        const auto put=[&](unsigned at,int value,unsigned size){for(unsigned i=0;i<size;++i)raw[at+i]=std::uint8_t(unsigned(value)>>(8*i));};
        for(unsigned scenario=0;scenario<8;++scenario){
            const unsigned axis=scenario<6?scenario/2:1;
            const float rate=scenario<6?float((scenario%2?-1:1)*std::numbers::pi/4):scenario==6?0.05f:0.0f;
            const unsigned frames=scenario<6?240:600;
            traces.write(reinterpret_cast<const char*>(&axis),4);traces.write(reinterpret_cast<const char*>(&rate),4);traces.write(reinterpret_cast<const char*>(&frames),4);
            v.physical_neutral.Reset();
            for(unsigned frame=0;frame<=frames;++frame){
                for(unsigned i=15;i<30;++i)raw[i]=0;
                const double angle=rate*frame/120.0;
                const double ax=axis==2?std::sin(angle):0;
                const double ay=axis==1?1:std::cos(angle);
                const double az=axis==0?-std::sin(angle):0;
                put(15,int(std::lround(az*8000)),2);put(17,int(std::lround(ax*8000)),2);put(19,int(std::lround(-ay*8000)),2);
                constexpr double scale=(1200.0/154000.0)*(std::numbers::pi/180.0);
                put(axis==0?24:axis==1?27:21,frame?int(std::lround(rate/scale))*(axis==0?1:-1):0,3);
                feed();WritePhysicalTestRecord(v,traces);
            }
        }
        if(!traces)throw std::runtime_error("Physical motion trace export failed");
        v.physical_neutral.Reset();
    }
    OpenBlueMenu(v);raw[3]=2;feed();raw[3]=0;feed();
    if(v.blue_open||v.blue_latched||!v.home_until)throw std::runtime_error("Short HOME in DoubleShot did not return to native HOME");
    v.home_until=0;
    // No painted controls or invisible touch targets on the game image.
    v.blue_open=false;v.overlay_open=false;v.amiibo_open=false;v.panel=false;v.setup=false;v.linked=true;
    Canvas clean;const auto screen=GetDC(nullptr);clean.Prepare(screen,854,480);ReleaseDC(nullptr,screen);
    RECT bounds{0,0,854,480};const auto brush=CreateSolidBrush(RGB(17,43,91));FillRect(clean.dc,&bounds,brush);DeleteObject(brush);
    PaintOverlay(v,clean.dc,bounds,L"test");
    const auto areas=OverlayAreas(v.window,bounds);
    if(GetPixel(clean.dc,areas.menu.left+5,areas.menu.top+5)!=RGB(17,43,91)||
       GetPixel(clean.dc,areas.amiibo.left+5,areas.amiibo.top+5)!=RGB(17,43,91))throw std::runtime_error("A control is still burned into the GamePad game image");
    if(OverlayPress(v,{areas.menu.left+5,areas.menu.top+5})||OverlayPress(v,{areas.amiibo.left+5,areas.amiibo.top+5}))
        throw std::runtime_error("Invisible overlay hit target intercepted game touch");
    if(!IsRectEmpty(&areas.menu)||!IsRectEmpty(&areas.home)||!IsRectEmpty(&areas.amiibo))throw std::runtime_error("Gameplay still has digital button hit rectangles");
    v.show_home=true;v.azahar=false;v.home_until=0;
    for(const POINT point:std::array<POINT,3>{{{28,22},{28,452},{427,452}}}){
        const auto tx=unsigned(100+point.x*3895/853),ty=unsigned(3895-point.y*3695/479);
        for(unsigned i=0;i<10;++i){raw[36+4*i]=std::uint8_t(tx);raw[37+4*i]=std::uint8_t(tx>>8);raw[38+4*i]=std::uint8_t(ty);raw[39+4*i]=std::uint8_t(ty>>8);}
        raw[37]|=0x10;feed();
        if(!v.touch||v.blue_open||v.amiibo_open||v.home_until)throw std::runtime_error("Raw GamePad touch at a former menu/NFC/HOME location was intercepted");
        raw[37]&=15;feed();
    }
    v.show_home=false;
    for(unsigned host=1;host<=2;++host){
        v.azahar=true;v.melonds=host==2;
        for(const POINT point:std::array<POINT,5>{{{2,2},{851,2},{2,477},{851,477},{427,240}}}){
            const auto tx=unsigned(100+point.x*3895/853),ty=unsigned(3895-point.y*3695/479);
            for(unsigned i=0;i<10;++i){raw[36+4*i]=std::uint8_t(tx);raw[37+4*i]=std::uint8_t(tx>>8);raw[38+4*i]=std::uint8_t(ty);raw[39+4*i]=std::uint8_t(ty>>8);}
            raw[37]|=0x10;feed();
            const int sx=(int(v.x)-92)*320/3883,sy=(3841-int(v.y))*240/3440;
            if(!v.touch||std::abs(sx-point.x*320/854)>1||std::abs(sy-point.y*240/480)>1)
                throw std::runtime_error("Physical 3DS/DS touch does not match the full GamePad image");
            raw[37]&=15;feed();
        }
    }
    std::cout<<"PASS full bottom-screen touch: actual raw GamePad packets reach 3DS and DS source corners and centre within one source pixel, without old side bars.\n";
    v.output.Stop();
    for(unsigned i=0;i<3;++i)doubleshot::desktop::Withdraw(i);
    std::cout<<"PASS blue GamePad menu: three DPAPI endpoints, platform portal layouts, nested NFC folders/Up, pairing, HOME short/three-second hold, menu latch, raw IMU, zero gameplay hit rectangles, raw GamePad touch through former menu/NFC/HOME locations and rendered previews.\n";
}
