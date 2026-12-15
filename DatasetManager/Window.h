#pragma once
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <atomic>
#include <filesystem>
#include <string>
#include <mutex>
#include <thread>

namespace dataset_ui {
struct Window {
    HWND h{}, paths[3]{}, mode{}, eval{}, status{};
    HBRUSH bg = CreateSolidBrush(RGB(18,23,33)), panel = CreateSolidBrush(RGB(34,43,59));
    HFONT font{}, title{};
    std::thread worker;
    std::atomic<bool> cancel{false};
    std::atomic<int> result{-1};
    std::mutex guard;
    std::wstring pending;
    int dpi=96;
    int evaluate=0;
    int px(int n) { return MulDiv(n,dpi,96); }
    HFONT face(int size,int weight) {
        return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,
                          CLEARTYPE_QUALITY,0,L"Segoe UI");
    }
    ~Window() {
        cancel=true;
        if(worker.joinable())worker.join();
        DeleteObject(font); DeleteObject(title); DeleteObject(bg); DeleteObject(panel);
    }
    HWND item(const wchar_t* cls,const wchar_t* label,int id,int x,int y,int w,int height,DWORD style) {
        HWND child=CreateWindowW(cls,label,WS_CHILD|WS_VISIBLE|style,px(x),px(y),px(w),px(height),
                                 h,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(child,WM_SETFONT,(WPARAM)(id==20?title:font),TRUE);
        return child;
    }
    void button(int id,const wchar_t* label,int x,int y,int w) {
        item(L"BUTTON",label,id,x,y,w,36,WS_TABSTOP|BS_OWNERDRAW);
    }
    void init() {
        font=face(15,400); title=face(25,650);
        item(L"STATIC",L"Chord Extractor   /   Dataset Manager",20,26,18,628,36,0);
        item(L"STATIC",L"Procesamiento local     \u00b7     WAV y MIDI independientes     \u00b7     Sin subidas",21,27,60,626,26,0);
        const wchar_t* labels[]={L"Audio WAV",L"Archivos MIDI",L"Destino"};
        for(int i=0;i<3;i++) {
            int y=104+i*51;
            item(L"STATIC",labels[i],0,27,y+7,105,24,0);
            paths[i]=item(L"EDIT",L"",30+i,138,y+2,394,29,WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL);
            button(i+1,L"Elegir...",545,y-2,108);
        }
        item(L"STATIC",L"Generaci\u00f3n",0,27,272,108,24,0);
        mode=item(L"COMBOBOX",L"",4,138,267,230,190,CBS_DROPDOWNLIST|WS_TABSTOP|WS_VSCROLL);
        for(auto s:{L"Solo inventario",L"1 WAV por MIDI",L"2 WAV por MIDI",L"3 WAV por MIDI",L"Reutilizar pares"})
            SendMessageW(mode,CB_ADDSTRING,0,(LPARAM)s);
        SendMessageW(mode,CB_SETCURSEL,0,0);
        eval=item(L"BUTTON",L"Evaluar: No",5,389,262,264,36,BS_OWNERDRAW|WS_TABSTOP);
        EnableWindow(eval,FALSE);
        item(L"STATIC",L"Elige al menos una carpeta de entrada y un destino para los resultados.",0,27,316,626,26,0);
        status=item(L"STATIC",L"Listo",22,27,358,626,58,SS_NOPREFIX|SS_PATHELLIPSIS);
        button(6,L"Iniciar",27,425,172);
        button(7,L"Cancelar",211,425,136);
        button(8,L"Abrir destino",481,425,172);
        EnableWindow(GetDlgItem(h,7),FALSE);
    }
    std::wstring path(int i) {
        std::wstring s(GetWindowTextLengthW(paths[i])+1,0);
        s.resize(GetWindowTextW(paths[i],s.data(),int(s.size())));
        return s;
    }
    void choose(int i) {
        IFileOpenDialog* d=nullptr;
        if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&d)))) {
            SetWindowTextW(status,L"Escribe la ruta de la carpeta manualmente."); return;
        }
        d->SetOptions(FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT);
        IShellItem* folder=nullptr;
        if(SUCCEEDED(d->Show(h)) && SUCCEEDED(d->GetResult(&folder))) {
            PWSTR name=nullptr;
            if(SUCCEEDED(folder->GetDisplayName(SIGDN_FILESYSPATH,&name))) {
                SetWindowTextW(paths[i],name); CoTaskMemFree(name);
            }
            folder->Release();
        }
        d->Release();
    }
    int variants() { return int(SendMessageW(mode,CB_GETCURSEL,0,0)); }
    void busy(bool on) {
        for(auto edit:paths)EnableWindow(edit,!on);
        for(int i=1;i<=6;i++)EnableWindow(GetDlgItem(h,i),!on);
        EnableWindow(eval,!on && variants()>0);
        EnableWindow(GetDlgItem(h,7),on);
    }
    bool folder(const std::wstring& s) {
        DWORD flags=GetFileAttributesW(s.c_str());
        return flags!=INVALID_FILE_ATTRIBUTES && (flags&FILE_ATTRIBUTE_DIRECTORY);
    }
    void start() {
        auto a=path(0),b=path(1),out=path(2);
        int n=variants();
        if(n==4)a.clear();
        int check=n>0 ? evaluate : 0;
        if((a.empty()&&b.empty())||!folder(out)||(!a.empty()&&!folder(a))||(!b.empty()&&!folder(b))) {
            SetWindowTextW(status,L"Selecciona carpetas existentes para la entrada y el destino.");return;
        }
        if(n>0 && b.empty()) {SetWindowTextW(status,L"Selecciona la carpeta MIDI o el dataset con pares.jsonl.");return;}
        cancel=false;result=-1;pending.clear();
        busy(true); SetWindowTextW(status,L"Iniciando...");
        try {
            if(!SetTimer(h,1,160,nullptr))throw 1;
            worker=std::thread([this,a,b,out,n,check] {
                try {
                    result=runDataset(a,b,out,n,check,cancel,[this](std::wstring s) {
                        std::lock_guard<std::mutex> lock(guard);
                        pending=std::move(s);
                    });
                } catch(...) {result=1;}
            });
        } catch(...) {KillTimer(h,1);busy(false);SetWindowTextW(status,L"Error al iniciar el proceso.");}
    }
    void tick() {
        int r=result.load();
        if(r>=0){KillTimer(h,1);worker.join();busy(false);}
        std::wstring s;
        {std::lock_guard<std::mutex> lock(guard);s=pending;}
        if(r>=0)s=std::wstring(r==0?L"Completado. ":r==2?L"Cancelado. ":L"Error. ")+s;
        if(!s.empty())SetWindowTextW(status,s.c_str());
    }
    void command(int id,int event) {
        if(id==7){cancel=true;EnableWindow(GetDlgItem(h,7),FALSE);SetWindowTextW(status,L"Cancelando...");return;}
        if(id==8){
            auto out=path(2);
            if(folder(out))ShellExecuteW(h,L"open",out.c_str(),nullptr,nullptr,SW_SHOW);
            else SetWindowTextW(status,L"Selecciona una carpeta de destino existente.");
            return;
        }
        if(worker.joinable())return;
        if(id>=1 && id<=3)choose(id-1);
        if(id==4 && event==CBN_SELCHANGE){
            EnableWindow(eval,variants()>0);
            SetWindowTextW(status,variants()==4 ? L"En Archivos MIDI elige la carpeta con pares.jsonl. Se ignora Audio WAV." : L"Listo");
        }
        if(id==5 && event==BN_CLICKED){
            evaluate=(evaluate+1)%3;
            SetWindowTextW(eval,evaluate==2?L"Evaluar: 4 modos":evaluate==1?L"Evaluar: High Accuracy":L"Evaluar: No");
            InvalidateRect(eval,nullptr,TRUE);
        }
        if(id==6)start();
    }
    static LRESULT CALLBACK proc(HWND win,UINT msg,WPARAM wp,LPARAM lp) {
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(win,GWLP_USERDATA));
        if(msg==WM_NCCREATE) {
            self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(win,GWLP_USERDATA,(LONG_PTR)self);self->h=win;
        }
        if(!self)return DefWindowProcW(win,msg,wp,lp);
        switch(msg){
        case WM_CREATE:self->init();return 0;
        case WM_COMMAND:self->command(LOWORD(wp),HIWORD(wp));return 0;
        case WM_TIMER:if(self->worker.joinable())self->tick();return 0;
        case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:case WM_CTLCOLORBTN:{
            HDC dc=(HDC)wp;
            SetTextColor(dc,GetDlgCtrlID((HWND)lp)==20?RGB(91,236,191):RGB(218,228,242));
            SetBkColor(dc,msg==WM_CTLCOLOREDIT?RGB(34,43,59):RGB(18,23,33));
            return (LRESULT)(msg==WM_CTLCOLOREDIT?self->panel:self->bg);
        }
        case WM_DRAWITEM:{
            auto d=(DRAWITEMSTRUCT*)lp;
            bool enabled=!(d->itemState&ODS_DISABLED),primary=(d->CtlID==6 || (d->CtlID==5 && self->evaluate)) && enabled;
            SetDCBrushColor(d->hDC,primary?RGB(91,236,191):RGB(40,54,74));
            FillRect(d->hDC,&d->rcItem,(HBRUSH)GetStockObject(DC_BRUSH));
            SetBkMode(d->hDC,TRANSPARENT);
            SetTextColor(d->hDC,primary?RGB(10,26,33):enabled?RGB(235,240,251):RGB(136,150,169));
            wchar_t label[64]{}; GetWindowTextW(d->hwndItem,label,64);
            DrawTextW(d->hDC,label,-1,&d->rcItem,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
            if(d->itemState&ODS_FOCUS)DrawFocusRect(d->hDC,&d->rcItem);
            return TRUE;
        }
        case WM_CLOSE:
            if(self->worker.joinable()){self->command(7,0);return 0;}
            DestroyWindow(win);return 0;
        case WM_DESTROY:PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(win,msg,wp,lp);
    }
};
}
inline int launchWindow() {
    SetProcessDPIAware();
    HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    dataset_ui::Window ui;
    HDC dc=GetDC(nullptr);ui.dpi=GetDeviceCaps(dc,LOGPIXELSX);ReleaseDC(nullptr,dc);
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=dataset_ui::Window::proc;
    cls.lpszClassName=L"ChordExtractorDatasetManager";cls.hbrBackground=ui.bg;
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    RegisterClassW(&cls);
    DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    RECT rect{0,0,ui.px(680),ui.px(490)};AdjustWindowRect(&rect,style,FALSE);
    auto h=CreateWindowW(cls.lpszClassName,L"Chord Extractor Dataset Manager",style,
                         CW_USEDEFAULT,CW_USEDEFAULT,rect.right-rect.left,rect.bottom-rect.top,
                         nullptr,nullptr,cls.hInstance,&ui);
    if(h) {
        ShowWindow(h,SW_SHOW);MSG m{};
        while(GetMessageW(&m,nullptr,0,0)>0) {
            if(!IsDialogMessageW(h,&m)){TranslateMessage(&m);DispatchMessageW(&m);}
        }
    }
    UnregisterClassW(cls.lpszClassName,cls.hInstance);
    if(SUCCEEDED(com))CoUninitialize();
    return h?0:1;
}
