#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <memory>
#include <json.hpp>
namespace fs=std::filesystem;
using std::wstring;
using Handle=std::unique_ptr<void,decltype(&CloseHandle)>;
using Web=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
struct Platform {
    fs::path root;
    Handle job{nullptr,CloseHandle},backend{nullptr,CloseHandle},gis{nullptr,CloseHandle};
    Handle stop{nullptr,CloseHandle},ready{nullptr,CloseHandle};
    Web session{nullptr,WinHttpCloseHandle};
    HWND window=nullptr,label=nullptr,open=nullptr;
    bool headless=false,started=false,closing=false;
    int code=0,failures=0;
    ULONGLONG deadline=0;
    void log(const wstring& text){
        std::ofstream(root/L"build/launcher.log",std::ios::app)<<fs::path(text).u8string()<<"\n";
        if(label)SetWindowTextW(label,text.c_str());
    }
    int error(int id,const wstring& text){
        log(text);
        if(!headless)MessageBoxW(window,text.c_str(),L"遥感空间决策平台",MB_ICONERROR);
        return id;
    }
    static bool available(int port){
        SOCKET s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        if(s==INVALID_SOCKET)return false;
        BOOL exclusive=TRUE;
        setsockopt(s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof exclusive);
        sockaddr_in a{};
        a.sin_family=AF_INET;
        a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        a.sin_port=htons(static_cast<u_short>(port));
        bool free=bind(s,reinterpret_cast<sockaddr*>(&a),sizeof a)==0;
        closesocket(s);
        return free;
    }
    Handle spawn(const fs::path& exe,const wstring& args,const wchar_t* filename){
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        Handle output(CreateFileW((root/L"build"/filename).c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr),CloseHandle);
        Handle input(CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr),CloseHandle);
        if(output.get()==INVALID_HANDLE_VALUE||input.get()==INVALID_HANDLE_VALUE)throw wstring(L"无法创建服务日志");
        STARTUPINFOW si{};
        si.cb=sizeof(si);
        si.dwFlags=STARTF_USESTDHANDLES;
        si.hStdInput=input.get();
        si.hStdOutput=si.hStdError=output.get();
        PROCESS_INFORMATION pi{};
        auto cmd=L"\""+exe.wstring()+L"\" "+args;
        if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,root.c_str(),&si,&pi))
            throw wstring(L"无法启动 ")+exe.wstring();
        Handle process(pi.hProcess,CloseHandle),thread(pi.hThread,CloseHandle);
        if(!AssignProcessToJobObject(job.get(),pi.hProcess)||ResumeThread(pi.hThread)==DWORD(-1)){
            TerminateProcess(pi.hProcess,1);
            throw wstring(L"无法托管子进程");
        }
        return process;
    }
    std::string request(int port,const wchar_t* path,bool post=false){
        Web connection(WinHttpConnect(session.get(),L"127.0.0.1",static_cast<INTERNET_PORT>(port),0),WinHttpCloseHandle);
        if(!connection)return {};
        Web req(WinHttpOpenRequest(connection.get(),post?L"POST":L"GET",path,nullptr,nullptr,nullptr,0),WinHttpCloseHandle);
        if(!req)return {};
        DWORD redirect=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(req.get(),WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof redirect);
        char payload[]="{}";
        if(!WinHttpSendRequest(req.get(),L"Content-Type: application/json",DWORD(-1),post?payload:nullptr,post?2:0,post?2:0,0)||
            !WinHttpReceiveResponse(req.get(),nullptr))return {};
        DWORD status=0,size=sizeof status;
        if(!WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr)||status!=200)return {};
        std::string body;
        char buf[2048];DWORD n;
        while(body.size()<65536&&WinHttpReadData(req.get(),buf,sizeof buf,&n)&&n)body.append(buf,n);
        return body;
    }
    void browse(){
        if(!headless)ShellExecuteW(nullptr,L"open",L"http://127.0.0.1:8080/",nullptr,nullptr,SW_SHOWNORMAL);
    }
    void tick(){
        if(WaitForSingleObject(stop.get(),0)==WAIT_OBJECT_0)closing=true;
        if(WaitForSingleObject(backend.get(),0)!=WAIT_TIMEOUT||WaitForSingleObject(gis.get(),0)!=WAIT_TIMEOUT)
            throw wstring(L"服务已退出，请查看 build/backend.log 和 build/streamlit.log");
        if(closing){
            if(started){
                auto q=nlohmann::json::parse(request(8080,L"/api/native/performance",true),nullptr,false);
                if(q.is_object()&&(q.value("running",0)||q.value("queued",0))){
                    log(L"正在等待后台任务完成，请勿提交新任务。");
                    return;
                }
            }
            PostQuitMessage(0);
            return;
        }
        bool ok=request(8080,L"/api/health").find("\"ok\"")!=std::string::npos&&request(8501,L"/_stcore/health")=="ok";
        if(!ok){
            ResetEvent(ready.get());
            if(!started&&GetTickCount64()>deadline)throw wstring(L"服务启动超时，请检查 build 下的日志");
            if(started&&++failures==3)log(L"服务暂时无响应，正在重试…");
            return;
        }
        if(!started||failures){
            failures=0;
            SetEvent(ready.get());
            log(L"平台运行中     C++  8080     /     Streamlit  8501");
            if(open)EnableWindow(open,TRUE);
            if(!started)browse();
            started=true;
        }
    }
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto* self=reinterpret_cast<Platform*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(self){
            if(msg==WM_CLOSE||(msg==WM_COMMAND&&LOWORD(wp)==2)){
                SetEvent(self->stop.get());
                return 0;
            }
            if(msg==WM_COMMAND&&LOWORD(wp)==1){self->browse();return 0;}
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    void show(){
        WNDCLASSW wc{};
        wc.lpfnWndProc=proc;
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName=L"RemoteSensingLauncher";
        RegisterClassW(&wc);
        window=CreateWindowW(wc.lpszClassName,L"遥感空间决策平台",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,
                             CW_USEDEFAULT,CW_USEDEFAULT,470,174,nullptr,nullptr,wc.hInstance,nullptr);
        if(!window)throw wstring(L"无法创建启动器窗口");
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        auto child=[&](const wchar_t* cls,const wchar_t* title,int x,int y,int width,int id){
            HWND control=CreateWindowW(cls,title,WS_VISIBLE|WS_CHILD,x,y,width,35,window,reinterpret_cast<HMENU>(INT_PTR(id)),wc.hInstance,nullptr);
            SendMessageW(control,WM_SETFONT,WPARAM(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
            return control;
        };
        label=child(L"STATIC",L"正在启动服务…",24,24,408,0);
        open=child(L"BUTTON",L"打开网页",24,76,188,1);
        EnableWindow(open,FALSE);
        child(L"BUTTON",L"关闭平台",232,76,188,2);
        ShowWindow(window,SW_SHOW);
        if(!IsWindowVisible(window))ShowWindow(window,SW_SHOWNORMAL);
    }
    int run(const wstring& mode){
        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr,path,32768);
        root=fs::canonical(path).parent_path();
        if(!fs::exists(root/L"CMakeLists.txt"))root=root.parent_path().parent_path();
        headless=mode==L"--headless";
        auto name=L"Local\\RemoteLab-"+std::to_wstring(std::hash<wstring>{}(root.wstring()));
        auto stopName=name+L"-stop",readyName=name+L"-ready";
        if(mode==L"--status"||mode==L"--stop"){
            Handle owner(OpenMutexW(SYNCHRONIZE,FALSE,name.c_str()),CloseHandle);
            if(!owner)return 3;
            if(mode==L"--status"){
                Handle event(OpenEventW(SYNCHRONIZE,FALSE,readyName.c_str()),CloseHandle);
                return event&&WaitForSingleObject(event.get(),0)==WAIT_OBJECT_0?0:2;
            }
            Handle event(OpenEventW(EVENT_MODIFY_STATE,FALSE,stopName.c_str()),CloseHandle);
            if(!event||!SetEvent(event.get()))return 4;
            return WaitForSingleObject(owner.get(),15000)==WAIT_TIMEOUT?5:0;
        }
        Handle owner(CreateMutexW(nullptr,TRUE,name.c_str()),CloseHandle);
        if(!owner)return error(4,L"无法创建运行锁");
        if(GetLastError()==ERROR_ALREADY_EXISTS){
            Handle event(OpenEventW(SYNCHRONIZE,FALSE,readyName.c_str()),CloseHandle);
            if(event&&WaitForSingleObject(event.get(),0)==WAIT_OBJECT_0)browse();
            return 2;
        }
        stop.reset(CreateEventW(nullptr,TRUE,FALSE,stopName.c_str()));
        ready.reset(CreateEventW(nullptr,TRUE,FALSE,readyName.c_str()));
        if(!stop||!ready)return error(4,L"无法初始化控制事件");
        for(int port:{8080,8501})if(!available(port))
            return error(6,L"端口 "+std::to_wstring(port)+L" 已被占用，请先关闭原服务。未终止其他程序。");
        try{
            auto exe=root/L"build/Release/remote_backend.exe",python=root/L"build/gis-env/Scripts/python.exe";
            for(auto p:{exe,python,root/L"python/gis_app.py",root/L"web/index.html"})
                if(!fs::exists(p))throw wstring(L"请先运行首次安装，缺少 ")+p.filename().wstring();
            job.reset(CreateJobObjectW(nullptr,nullptr));
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
            info.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if(!job||!SetInformationJobObject(job.get(),JobObjectExtendedLimitInformation,&info,sizeof info))
                throw wstring(L"无法创建进程组");
            session.reset(WinHttpOpen(L"RemoteLab/1",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0));
            if(!session)throw wstring(L"无法初始化本地连接");
            WinHttpSetTimeouts(session.get(),500,500,500,1000);
            if(!headless)show();
            SetEnvironmentVariableW(L"REMOTE_TEST_PORT",nullptr);
            SetEnvironmentVariableW(L"PYTHONUTF8",L"1");
            backend=spawn(exe,L"",L"backend.log");
            gis=spawn(python,L"-m streamlit run python/gis_app.py --server.address 127.0.0.1 --server.port 8501 --server.headless true --browser.gatherUsageStats false",L"streamlit.log");
            deadline=GetTickCount64()+90000;
            HANDLE signal=stop.get();
            for(;;){
                MSG msg{};
                while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
                    if(msg.message==WM_QUIT)goto finish;
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                tick();
                if(!closing)MsgWaitForMultipleObjects(1,&signal,FALSE,started?1500:300,QS_ALLINPUT);
                else MsgWaitForMultipleObjects(0,nullptr,FALSE,500,QS_ALLINPUT);
            }
        }catch(const wstring& why){code=error(7,why);}
        finish:
        ResetEvent(ready.get());
        job.reset();
        for(auto h:{backend.get(),gis.get()})if(h)WaitForSingleObject(h,3000);
        ReleaseMutex(owner.get());
        return code;
    }
};
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR cmd,int){
    WSADATA data{};
    if(WSAStartup(MAKEWORD(2,2),&data))return 1;
    int result=1;
    try{
        int count=0;
        auto args=CommandLineToArgvW(GetCommandLineW(),&count);
        if(!args)return 8;
        wstring mode=count>1?args[1]:L"";
        LocalFree(args);
        if(count>2||(!mode.empty()&&mode!=L"--headless"&&mode!=L"--stop"&&mode!=L"--status"))return 8;
        Platform platform;
        result=platform.run(mode);
    }
    catch(const std::exception&){result=1;}
    WSACleanup();
    return result;
}
