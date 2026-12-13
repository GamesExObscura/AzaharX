// SPDX-License-Identifier: MIT
// The physical menu stays on the GamePad. Only this explicit pairing window is on the PC.
struct GamePadPairDialog {
    View* view{};HWND window{},status{},retry{},adapter{};
    doubleshot::pairing::Session session;
    std::uint64_t requestedAt{};bool sent{},success{},windowOwned{},forceNew{};
    Canvas surface;
    unsigned displayedCode{0xffffffffu},paintCount{},textWrites{},cardInvalidations{};
    bool visualInitialized{};
};
bool PairText(HWND control,std::wstring_view text){
    std::wstring current(GetWindowTextLengthW(control)+1,L'\0');
    current.resize(GetWindowTextW(control,current.data(),int(current.size())));
    if(current==text)return false;
    SetWindowTextW(control,std::wstring(text).c_str());return true;
}
void PairEnabled(HWND control,bool enabled){if(bool(IsWindowEnabled(control))!=enabled)EnableWindow(control,enabled);}
void PaintPairSuit(HDC dc,unsigned suit,RECT cell){
    const LONG cx=(cell.left+cell.right)/2,cy=(cell.top+cell.bottom)/2;
    const LONG scale=std::min(cell.right-cell.left,cell.bottom-cell.top)/2-17;
    const auto brush=CreateSolidBrush(suit==1||suit==2?RGB(209,46,67):RGB(13,46,85));
    const auto oldBrush=SelectObject(dc,brush),oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
    const auto point=[&](int x,int y){return POINT{cx+x*scale/100,cy+y*scale/100};};
    if(suit==2){POINT p[]{point(0,-90),point(70,0),point(0,90),point(-70,0)};Polygon(dc,p,4);}
    else if(suit==1||suit==0){
        const auto p=[&](int x,int y){return point(x,suit==1?y:-y*3/4-15);};
        BeginPath(dc);const auto start=p(0,82);MoveToEx(dc,start.x,start.y,nullptr);
        POINT a[]{p(-26,56),p(-83,12),p(-78,-35),p(-75,-90),p(-20,-99),p(0,-52),p(20,-99),p(75,-90),p(78,-35),p(83,12),p(26,56),p(0,82)};
        PolyBezierTo(dc,a,12);CloseFigure(dc);EndPath(dc);FillPath(dc);
        if(suit==0){POINT stem[]{point(-12,25),point(12,25),point(35,88),point(-35,88)};Polygon(dc,stem,4);}
    }else{
        for(const auto c:std::array<POINT,3>{point(0,-45),point(-42,12),point(42,12)}){
            const auto r=scale*43/100;Ellipse(dc,c.x-r,c.y-r,c.x+r,c.y+r);
        }
        POINT stem[]{point(-12,15),point(12,15),point(35,88),point(-35,88)};Polygon(dc,stem,4);
    }
    SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(brush);
}
void PaintPairDialog(GamePadPairDialog& state,HDC dc){
    RECT r{};GetClientRect(state.window,&r);const auto bg=CreateSolidBrush(RGB(7,65,130));FillRect(dc,&r,bg);DeleteObject(bg);
    const auto heading=CreateFontW(-23,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    const auto body=CreateFontW(-16,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    const auto previous=SelectObject(dc,heading);
    PutText(dc,{24,20,r.right-24,56},L"Pair Wii U GamePad",RGB(255,255,255));
    SelectObject(dc,body);
    PutText(dc,{24,65,r.right-24,93},L"Press the red SYNC button on the back of the GamePad.",RGB(223,239,255));
    PutText(dc,{24,94,r.right-24,122},L"Enter these four symbols on the GamePad, from left to right.",RGB(223,239,255));
    for(unsigned i=0;i<4;++i){
        RECT card{24+156L*i,145,166+156L*i,293};const auto white=CreateSolidBrush(RGB(248,252,255));FillRect(dc,&card,white);DeleteObject(white);
        if(state.session.HasSymbols())PaintPairSuit(dc,state.session.Symbols()[i],card);
        else PutText(dc,card,L"...",RGB(73,103,137));
    }
    SelectObject(dc,previous);DeleteObject(heading);DeleteObject(body);
}
void UpdatePairDialog(GamePadPairDialog& state){
    auto& v=*state.view;
    const auto window=state.window;
    if(!v.blue_fixture){
        MaintainBlueMenu(v);
        // Maintaining the receiver can process application shutdown.
        if(!IsWindow(window)||reinterpret_cast<GamePadPairDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA))!=&state)return;
        v.output.Maintain();
    }
    const auto s=v.output.Read();
    const bool needs_country=(s.capabilities&doubleshot::device::CountryConfig)&&s.countryStamp&&!s.countryConfigured;
    const bool country_ready=(!(s.capabilities&doubleshot::device::CountryConfig)||s.countryConfigured)&&!s.countryRestarting;
    if(!country_ready){KillTimer(state.window,2);state.sent=false;state.success=false;state.session={};}
    if(!state.sent&&country_ready){
        if(!state.forceNew&&s.state==doubleshot::device::State::Pairing&&s.code<256){state.sent=true;state.requestedAt=doubleshot::device::Now();}
        else if(v.output.Enabled()&&(s.capabilities&doubleshot::device::AdapterIdentified)&&
                (!(s.capabilities&doubleshot::device::CountryConfig)||s.countryConfigured)&&!s.countryRestarting){
            UCHAR code{};
            if(BCryptGenRandom(nullptr,&code,1,BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0){
                if(s.code<256&&code==s.code)++code;
                if(v.output.PairNew(code)){
                    state.session.Requested(code);state.sent=true;state.forceNew=false;state.requestedAt=doubleshot::device::Now();
                }
            }
        }
    }
    if(country_ready&&!state.forceNew)state.session.Observe(s.state==doubleshot::device::State::Pairing,s.code,
        s.state==doubleshot::device::State::Ready||s.state==doubleshot::device::State::Streaming);
    std::wstring message;
    if(state.session.Complete())message=L"GamePad paired. Connecting to the emulator...";
    else if(state.session.HasSymbols())message=L"Waiting for you to enter the symbols on the GamePad.";
    else if(state.sent)message=L"Starting pairing. Waiting for the C5 to reconnect...";
    else if(!v.output.Enabled())message=L"Connect the ESP32-C5 to USB. It will be detected automatically.";
    else if((s.capabilities&doubleshot::device::CountryConfig)&&!s.countryConfigured)message=L"Run the firmware installer to select the adapter country.";
    else message=L"Connecting to the ESP32-C5...";
    if(state.sent&&!state.session.HasSymbols()&&doubleshot::device::Now()-state.requestedAt>30'000'000)
        message=L"The C5 has not confirmed pairing yet. Check USB, then choose Try again.";
    state.textWrites+=PairText(state.status,message);
    state.textWrites+=PairText(state.retry,L"Try again");
    PairEnabled(state.retry,!needs_country&&!state.session.Complete()&&(state.session.HasSymbols()||!state.sent||doubleshot::device::Now()-state.requestedAt>30'000'000));
    PairEnabled(state.adapter,!state.session.Complete());
    const auto code=state.session.HasSymbols()?state.session.Code():0xffffffffu;
    if(!state.visualInitialized||state.displayedCode!=code){
        state.visualInitialized=true;state.displayedCode=code;
        const RECT cards{24,145,634,293};InvalidateRect(state.window,&cards,FALSE);++state.cardInvalidations;
    }
    if(state.session.Complete()&&!state.success){state.success=true;SetTimer(state.window,2,900,nullptr);}
}
LRESULT CALLBACK GamePadPairDialogProc(HWND window,UINT message,WPARAM w,LPARAM l){
    auto* state=reinterpret_cast<GamePadPairDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if(message==WM_NCCREATE){state=static_cast<GamePadPairDialog*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);state->window=window;SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(state));}
    if(!state)return DefWindowProcW(window,message,w,l);
    if(message==WM_CREATE){
        const auto add=[&](const wchar_t* cls,const wchar_t* text,DWORD style,int x,int y,int width,int height,int id){
            auto h=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,x,y,width,height,window,reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
            SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);return h;
        };
        state->status=add(L"STATIC",L"Connecting to the ESP32-C5...",SS_CENTER,24,316,610,44,0);
        state->adapter=add(L"BUTTON",L"Choose USB adapter",WS_TABSTOP,24,375,190,35,102);
        state->retry=add(L"BUTTON",L"Try again",WS_TABSTOP,324,375,150,35,101);
        add(L"BUTTON",L"Cancel",WS_TABSTOP,488,375,146,35,IDCANCEL);
        SetTimer(window,1,150,nullptr);return 0;
    }
    if(message==WM_ERASEBKGND)return 1;
    if(message==WM_PAINT){
        PAINTSTRUCT ps{};auto dc=BeginPaint(window,&ps);RECT size{};GetClientRect(window,&size);
        if(state->surface.Prepare(dc,size.right,size.bottom)){
            PaintPairDialog(*state,state->surface.dc);
            BitBlt(dc,ps.rcPaint.left,ps.rcPaint.top,ps.rcPaint.right-ps.rcPaint.left,ps.rcPaint.bottom-ps.rcPaint.top,
                state->surface.dc,ps.rcPaint.left,ps.rcPaint.top,SRCCOPY);
        }else PaintPairDialog(*state,dc);
        ++state->paintCount;EndPaint(window,&ps);return 0;
    }
    if(message==WM_CTLCOLORSTATIC){SetTextColor(reinterpret_cast<HDC>(w),RGB(255,255,255));SetBkColor(reinterpret_cast<HDC>(w),RGB(7,65,130));static const auto bg=CreateSolidBrush(RGB(7,65,130));return reinterpret_cast<LRESULT>(bg);}
    if(message==WM_TIMER){
        if(w==1)UpdatePairDialog(*state);
        else if(w==2){KillTimer(window,2);DestroyWindow(window);}
        return 0;
    }
    if(message==WM_COMMAND){
        if(LOWORD(w)==101){
            const auto s=state->view->output.Read();
            if((s.capabilities&doubleshot::device::CountryConfig)&&!s.countryConfigured){PairText(state->status,L"Run the firmware installer to select the adapter country.");return 0;}
            KillTimer(window,2);state->sent=false;state->success=false;state->forceNew=true;state->session={};UpdatePairDialog(*state);return 0;
        }
        if(LOWORD(w)==102){
            // Pairing chooses only the physical adapter. The Handheld PC chooser
            // has a mode-switch entry that must not expose its window here.
            const auto ports=doubleshot::device::NativePorts();const auto menu=CreatePopupMenu();
            for(unsigned i=0;i<ports.size();++i)AppendMenuW(menu,MF_STRING,10+i,ports[i].name.c_str());
            if(ports.empty())AppendMenuW(menu,MF_STRING|MF_GRAYED,1,L"Connect the ESP32-C5 native USB port");
            POINT at{};GetCursorPos(&at);const auto choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,at.x,at.y,0,window,nullptr);DestroyMenu(menu);
            if(!IsWindow(window)||reinterpret_cast<GamePadPairDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA))!=state)return 0;
            if(choice>=10&&choice<10+ports.size()){
                auto& v=*state->view;const auto& port=ports[choice-10];v.blue_usb_paused=false;
                if(v.output.Start(port.name,doubleshot::device::ExecutableDirectory())){
                    std::wofstream save(doubleshot::desktop::Root()/L"native-adapter.txt");save<<port.identity;
                    state->sent=false;state->success=false;state->forceNew=false;state->session={};
                }else SetWindowTextW(state->status,L"Could not open this C5. Close another app using the adapter, then try again.");
            }
            return 0;
        }
    }
    if(message==WM_CLOSE||(message==WM_COMMAND&&LOWORD(w)==IDCANCEL)){DestroyWindow(window);return 0;}
    if(message==WM_NCDESTROY){
        auto& v=*state->view;v.pair_dialog=nullptr;
        if(state->success){v.blue_latched=false;v.blue_autoresume=v.linked;v.blue_page=0;v.Changed();}
        if(!v.stop&&!v.blue_fixture&&!doubleshot::desktop::AnyApplication())PostMessageW(v.window,WM_CLOSE,0,0);
        SetWindowLongPtrW(window,GWLP_USERDATA,0);if(state->windowOwned)delete state;return 0;
    }
    return DefWindowProcW(window,message,w,l);
}
void ShowGamePadPairing(View& v){
    if(!v.blue_mode)return;
    if(IsWindow(v.pair_dialog)){ShowWindow(v.pair_dialog,SW_RESTORE);SetForegroundWindow(v.pair_dialog);return;}
    v.blue_usb_paused=false;OpenBlueMenu(v,2);
    WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=GamePadPairDialogProc;
    cls.lpszClassName=L"DoubleShotGamePadPairing";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hIcon=LoadIconW(cls.hInstance,MAKEINTRESOURCEW(101));RegisterClassW(&cls);
    auto state=std::make_unique<GamePadPairDialog>();state->view=&v;
    const auto window=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_DLGMODALFRAME,cls.lpszClassName,L"DoubleShot GamePad Edition - Pair Wii U GamePad",
        WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,680,465,nullptr,nullptr,cls.hInstance,state.get());
    if(!window){v.Status(L"Could not open GamePad pairing.");return;}
    state->windowOwned=true;state.release();v.pair_dialog=window;
    if(v.blue_fixture)SetWindowPos(window,nullptr,-20000,-20000,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    ShowWindow(window,v.blue_fixture?SW_SHOWNOACTIVATE:SW_SHOW);
    if(!v.blue_fixture)SetForegroundWindow(window);
}
void GamePadPairingSelfTest(View& v,const std::filesystem::path& directory){
    std::filesystem::create_directories(directory);
    for(unsigned code=0;code<256;++code){
        doubleshot::pairing::Session s;s.Requested(code);
        s.Observe(false,0xffffffffu,true);
        if(s.Complete()||s.HasSymbols())throw std::runtime_error("Old ready state completed a new pairing");
        s.Observe(true,code^255,false);
        if(s.HasSymbols())throw std::runtime_error("Unconfirmed symbols were shown");
        s.Observe(true,code,false);
        if(!s.HasSymbols()||s.Complete())throw std::runtime_error("Pairing symbols were not confirmed");
        const auto symbols=s.Symbols();
        for(unsigned i=0;i<4;++i)if(symbols[i]!=((code>>(6-2*i))&3))throw std::runtime_error("Pairing symbol order mismatch");
        s.Observe(false,0xffffffffu,false);
        if(s.Complete())throw std::runtime_error("An adapter restart was treated as pairing success");
        s.Observe(false,0xffffffffu,true);
        if(!s.Complete())throw std::runtime_error("Fresh GamePad readiness did not complete pairing");
    }
    v.blue_mode=true;v.blue_fixture=true;ShowWindow(v.window,SW_HIDE);
    if(!doubleshot::build::ReuseOrClose(v.window,1,doubleshot::build::RootToken(doubleshot::desktop::Root())))
        throw std::runtime_error("Existing receiver did not accept the pairing command");
    MSG wake{};if(!PeekMessageW(&wake,v.window,doubleshot::menu::WakeMessage,doubleshot::menu::WakeMessage,PM_REMOVE))
        throw std::runtime_error("Pairing command was not delivered to the existing receiver");
    DispatchMessageW(&wake);
    if(!IsWindowVisible(v.pair_dialog)||IsWindowVisible(v.window))throw std::runtime_error("Pairing dialog/main-window visibility mismatch");
    auto* state=reinterpret_cast<GamePadPairDialog*>(GetWindowLongPtrW(v.pair_dialog,GWLP_USERDATA));
    state->session.Requested(0x1b);state->session.Observe(true,0x1b,false);
    UpdatePairDialog(*state);RedrawWindow(v.pair_dialog,nullptr,nullptr,RDW_UPDATENOW|RDW_ALLCHILDREN);
    const auto painted=state->paintCount,textWrites=state->textWrites,invalidations=state->cardInvalidations;
    for(unsigned tick=0;tick<250;++tick)UpdatePairDialog(*state);
    if(state->paintCount!=painted||state->textWrites!=textWrites||state->cardInvalidations!=invalidations||GetUpdateRect(v.pair_dialog,nullptr,FALSE))
        throw std::runtime_error("Unchanged pairing status triggered repeated redraws");
    RECT size{};GetClientRect(v.pair_dialog,&size);Canvas canvas;const auto dc=GetDC(v.pair_dialog);
    const bool ok=canvas.Prepare(dc,size.right,size.bottom);ReleaseDC(v.pair_dialog,dc);
    if(!ok)throw std::runtime_error("Pairing preview allocation failed");
    PaintPairDialog(*state,canvas.dc);GdiFlush();
    BITMAPINFO bitmap{};bitmap.bmiHeader={sizeof(BITMAPINFOHEADER),size.right,-size.bottom,1,32,BI_RGB};
    std::vector<std::uint32_t> pixels(size.right*size.bottom);
    SelectObject(canvas.dc,canvas.old);
    const auto lines=GetDIBits(canvas.dc,canvas.bitmap,0,size.bottom,pixels.data(),&bitmap,DIB_RGB_COLORS);
    SelectObject(canvas.dc,canvas.bitmap);
    if(lines!=size.bottom)throw std::runtime_error("Pairing preview readback failed");
    std::array<unsigned,4> counts{};
    for(unsigned i=0;i<4;++i)for(unsigned y=145;y<293;++y)for(unsigned x=24+156*i;x<166+156*i;++x){
        const auto pixel=pixels[y*size.right+x]&0xffffff;
        if(std::min({pixel&255,(pixel>>8)&255,(pixel>>16)&255})<180)++counts[i];
    }
    for(const auto n:counts)if(n<500)throw std::runtime_error("A pairing symbol was blank");
    BITMAPINFOHEADER info{sizeof(BITMAPINFOHEADER),size.right,-size.bottom,1,32,BI_RGB};
    BITMAPFILEHEADER header{};header.bfType=0x4d42;header.bfOffBits=sizeof(header)+sizeof(info);header.bfSize=DWORD(header.bfOffBits+size.right*size.bottom*4);
    std::ofstream image(directory/L"pairing-symbols.bmp",std::ios::binary);image.write(reinterpret_cast<char*>(&header),sizeof(header));image.write(reinterpret_cast<char*>(&info),sizeof(info));image.write(reinterpret_cast<const char*>(pixels.data()),size.right*size.bottom*4);
    SendMessageW(v.pair_dialog,WM_COMMAND,101,0);
    if(!state->forceNew||state->sent||state->session.HasSymbols()||state->session.Complete())
        throw std::runtime_error("Retry did not wait for a fresh pairing request");
    state->forceNew=false;state->session.Requested(0x1b);state->session.Observe(true,0x1b,false);state->session.Observe(false,0xffffffffu,true);
    UpdatePairDialog(*state);
    if(!state->success||IsWindowEnabled(state->retry)||IsWindowEnabled(state->adapter))
        throw std::runtime_error("Pairing success did not arm independent auto-close");
    SendMessageW(v.pair_dialog,WM_TIMER,2,0);
    if(v.pair_dialog||!IsWindow(v.window))throw std::runtime_error("Pairing dialog did not close independently");
    std::ofstream report(directory/L"result.json");report<<"{\"Passed\":true,\"SymbolCodesVerified\":256,\"GraphicalSymbols\":true,\"ExistingReceiverWakeOpensPairing\":true,\"RetryWaitsForFreshPairing\":true,\"SuccessAutoCloses\":true,\"MainWindowHidden\":true,\"IdlePollsWithoutRepaint\":250,\"BufferedPaint\":true,\"PhysicalUsbOpened\":false,\"FirmwareFlashed\":false}";
    std::cout<<"PASS: 256 pairing codes, stale-ready/restart rejection, graphical symbols, PC dialog visibility and independent close. No physical USB opened.\n";
}
void CheckInstallerOnlyCountry(View& v){
    if(!v.output.TestRegion(false))throw std::runtime_error("Unconfigured region fixture failed");
    ShowGamePadPairing(v);
    auto* pairState=reinterpret_cast<GamePadPairDialog*>(GetWindowLongPtrW(v.pair_dialog,GWLP_USERDATA));
    if(!pairState)throw std::runtime_error("Pairing window fixture missing");
    UpdatePairDialog(*pairState);
    SendMessageW(v.window,doubleshot::menu::WakeMessage,4,0);
    if(FindWindowW(L"DoubleShotPrivateCountrySetup",nullptr)||IsWindowVisible(v.window)||IsWindowEnabled(pairState->retry))
        throw std::runtime_error("Missing country opened emulator country UI or allowed pairing before installation setup");
    DestroyWindow(v.pair_dialog);
    if(!v.output.TestRegion(true))throw std::runtime_error("Configured region fixture failed");
    std::cout<<"PASS installer-only region setup: no country dialog during emulator pairing or legacy wake.\n";
}
