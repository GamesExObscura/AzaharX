#define wmain DoubleShotInteractiveMain
#include "AllyReceiver.cpp"
#undef wmain

int wmain(int argc,wchar_t** argv) {
    try {
        if(argc==4 && std::wstring_view(argv[1])==L"--read-options") {
            View fresh;fresh.preferences=argv[2];fresh.LoadOptions();
            const auto mask=std::stoul(argv[3]);
            return fresh.show_home==bool(mask&1) && fresh.mic_enabled==bool(mask&2) &&
                fresh.camera_enabled==bool(mask&4)?0:1;
        }
        static_assert(ctl::MotorStrength(32000,65535,0)==0);
        static_assert(ctl::MotorStrength(32000,65535,50)==32000);
        static_assert(ctl::MotorStrength(32000,65535,100)==65535);
        static_assert(ctl::MotorStrength(128,255,100)==255);
        const auto scratch=std::filesystem::temp_directory_path()/
            (L"Double-Shot-peripheral-check-"+std::to_wstring(a::Now()));
        std::filesystem::create_directory(scratch);
        View view;
        view.preferences=scratch/L"controls.txt";
        for(unsigned mask=0;mask<8;++mask) {
            view.show_home=(mask&1)!=0;view.mic_enabled=(mask&2)!=0;view.camera_enabled=(mask&4)!=0;
            if(!view.SaveOptions()) throw std::runtime_error("Options did not save atomically");
            View saved;saved.preferences=view.preferences;saved.LoadOptions();
            if(saved.show_home!=bool(mask&1) || saved.mic_enabled!=bool(mask&2) ||
               saved.camera_enabled!=bool(mask&4) || saved.mic_state!=(mask&2?1:0) ||
               saved.camera_state!=(mask&4?1:0)) throw std::runtime_error("HOME/mic/camera checks did not survive reload");
            wchar_t executable[MAX_PATH]{};GetModuleFileNameW(nullptr,executable,MAX_PATH);
            auto command=L"\""+std::wstring(executable)+L"\" --read-options \""+
                view.preferences.wstring()+L"\" "+std::to_wstring(mask);
            STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION child{};
            if(!CreateProcessW(nullptr,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child))
                throw std::runtime_error("Preference restart fixture failed to start");
            const auto wait=WaitForSingleObject(child.hProcess,10000);DWORD status=1;
            GetExitCodeProcess(child.hProcess,&status);CloseHandle(child.hThread);CloseHandle(child.hProcess);
            if(wait!=WAIT_OBJECT_0 || status) throw std::runtime_error("Preferences did not survive process restart");
        }
        { std::ofstream invalid_options(view.OptionsPath());invalid_options<<"DoubleShot-options 1 8\n"; }
        View bad_options;bad_options.preferences=view.preferences;bad_options.LoadOptions();
        if(bad_options.show_home || bad_options.mic_enabled || bad_options.camera_enabled)
            throw std::runtime_error("Invalid options accepted");
        a::CameraRetry retry;
        if(!retry.Ready(1)) throw std::runtime_error("Camera initial attempt blocked");
        retry.Failed(10);
        if(retry.Ready(1000009) || !retry.Ready(1000010)) throw std::runtime_error("Camera retry was not bounded");
        retry.Failed(1000010);
        if(retry.Ready(3000009) || !retry.Ready(3000010)) throw std::runtime_error("Camera backoff incorrect");
        retry.Reset();if(!retry.Ready(1)) throw std::runtime_error("Camera did not recover");
        view.rumble_strength=85; view.SaveRumble();
        View reload; reload.preferences=view.preferences; reload.LoadRumble();
        if (reload.rumble_strength!=85) throw std::runtime_error("Rumble preference did not reload");
        std::ofstream(view.RumblePath())<<"101\n";
        View invalid; invalid.preferences=view.preferences; invalid.LoadRumble();
        if (invalid.rumble_strength!=50) throw std::runtime_error("Invalid rumble preference accepted");
        view.nfc_family=nfc::Family::Skylanders;
        ScanAmiibo(view,{});
        if (!view.amiibo_to_send.empty() || view.amiibo_result!=-2)
            throw std::runtime_error("Offline Skylanders removal guard changed");
        if (!SelfTest()) throw std::runtime_error("Touch/motion/canvas/timing self-test failed");
        if (!ControllerSelfTest(false) || !ControllerSelfTest(true))
            throw std::runtime_error("SDL/raw controller fixtures failed");
        if (!DirectDs4SelfTest()) throw std::runtime_error("DS4 report/motion/rumble/IO fixtures failed");
        std::cout<<"PASS: all8 HOME/mic/camera preferences across process restart, invalid-file defaults, bounded camera reconnect, original offline removal guard, rumble save/reload/range and live SDL/DS4 strength changes, buttons, both sticks, touch, motion, canvas and timing; no physical devices captured\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
