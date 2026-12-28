/* SPDX-License-Identifier: GPL-2.0-only */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "settings.h"
#include "config-save.h"

enum { SETTINGS_SAVE=700,SETTINGS_CLOSE,SETTINGS_FIELD=720,SETTINGS_AUDIO=740,SETTINGS_SCALE };
static const char *keys[]={"vcpu","memory","width","height","hz","battery_hz","density"};
static const char *labels[]={"CPU cores","Memory (MiB)","Width (pixels)","Height (pixels)","Refresh limit (Hz)","Battery limit (Hz)","Density (DPI)"};
static const int minimum[]={1,1024,320,320,24,24,120},maximum[]={64,65536,8192,8192,240,240,640};
typedef struct {
    HWND window,field[7],audio,scale,message;
    HFONT font;HBRUSH brush;COLORREF background,foreground;
    UINT dpi;char path[MAX_PATH],initial[9][32];
} Settings;
static Settings settings;
typedef struct {UINT old_dpi,new_dpi;} DpiChange;
static BOOL CALLBACK scale_child(HWND child,LPARAM parameter)
{
    if(GetParent(child)!=settings.window)return TRUE;
    DpiChange *change=(DpiChange*)parameter;RECT r;GetWindowRect(child,&r);
    MapWindowPoints(NULL,settings.window,(POINT*)&r,2);
    SetWindowPos(child,NULL,MulDiv(r.left,change->new_dpi,change->old_dpi),MulDiv(r.top,change->new_dpi,change->old_dpi),
        MulDiv(r.right-r.left,change->new_dpi,change->old_dpi),MulDiv(r.bottom-r.top,change->new_dpi,change->old_dpi),SWP_NOZORDER|SWP_NOACTIVATE);
    SendMessageA(child,WM_SETFONT,(WPARAM)settings.font,TRUE);return TRUE;
}
static int px(int value){return MulDiv(value,(int)settings.dpi,96);}
static HWND control(const char *kind,const char *text,DWORD style,int id,int x,int y,int w,int h)
{
    HWND child=CreateWindowExA(!strcmp(kind,"EDIT")?WS_EX_CLIENTEDGE:0,kind,text,WS_CHILD|WS_VISIBLE|style,
        px(x),px(y),px(w),px(h),settings.window,(HMENU)(INT_PTR)id,GetModuleHandleA(NULL),NULL);
    SendMessageA(child,WM_SETFONT,(WPARAM)settings.font,TRUE);return child;
}
static void colors(void)
{
    DWORD light=1,size=sizeof(light);HIGHCONTRASTA high={sizeof(high),0,NULL};
    SystemParametersInfoA(SPI_GETHIGHCONTRAST,sizeof(high),&high,0);
    RegGetValueA(HKEY_CURRENT_USER,"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize","AppsUseLightTheme",RRF_RT_REG_DWORD,NULL,&light,&size);
    bool contrast=(high.dwFlags&HCF_HIGHCONTRASTON)!=0;
    settings.background=contrast?GetSysColor(COLOR_WINDOW):light?RGB(250,250,250):RGB(32,32,32);
    settings.foreground=contrast?GetSysColor(COLOR_WINDOWTEXT):light?RGB(28,28,28):RGB(240,240,240);
    HMODULE dwm=LoadLibraryA("dwmapi.dll");
    if(dwm){
        typedef HRESULT (WINAPI *SetAttribute)(HWND,DWORD,LPCVOID,DWORD);
        SetAttribute set=(SetAttribute)(void*)GetProcAddress(dwm,"DwmSetWindowAttribute");BOOL dark=!contrast && !light;
        if(set)set(settings.window,20,&dark,sizeof(dark));FreeLibrary(dwm);
    }
    if(settings.brush)DeleteObject(settings.brush);settings.brush=CreateSolidBrush(settings.background);
    InvalidateRect(settings.window,NULL,TRUE);
}
static void save(void)
{
    ConfigChange changes[9];char values[9][32],error[256];size_t count=0;
    for(int i=0;i<7;i++){
        char *end;GetWindowTextA(settings.field[i],values[i],sizeof(values[i]));
        long value=strtol(values[i],&end,10);
        if(!values[i][0] || *end || (value!=0 && (value<minimum[i] || value>maximum[i])) || (value==0 && i<4)){
            snprintf(error,sizeof(error),"%s: enter %d..%d%s.",labels[i],minimum[i],maximum[i],i>=4?", or 0 for automatic":"");
            SetWindowTextA(settings.message,error);SetFocus(settings.field[i]);return;
        }
        snprintf(values[i],sizeof(values[i]),"%ld",value);
        if(strcmp(values[i],settings.initial[i]))changes[count++]=(ConfigChange){keys[i],values[i]};
    }
    strcpy(values[7],SendMessageA(settings.audio,BM_GETCHECK,0,0)==BST_CHECKED?"on":"off");
    strcpy(values[8],SendMessageA(settings.scale,BM_GETCHECK,0,0)==BST_CHECKED?"yes":"no");
    if(strcmp(values[7],settings.initial[7]))changes[count++]=(ConfigChange){"audio",values[7]};
    if(strcmp(values[8],settings.initial[8]))changes[count++]=(ConfigChange){"guest_scale",values[8]};
    if(!count){SetWindowTextA(settings.message,"No settings changed.");return;}
    if(!config_save(settings.path,changes,count,error,sizeof(error))){SetWindowTextA(settings.message,error);return;}
    for(int i=0;i<9;i++)strcpy(settings.initial[i],values[i]);
    SetWindowTextA(settings.message,"Saved. Close and reopen Habumi to apply these changes.");
    registro_riga(REG_GUSCIO,"settings: saved atomically; restart required to apply changes");
}
static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp)
{
    switch(message){
    case WM_COMMAND:
        if(LOWORD(wp)==SETTINGS_SAVE)save();
        else if(LOWORD(wp)==SETTINGS_CLOSE || LOWORD(wp)==IDCANCEL)DestroyWindow(window);
        return 0;
    case WM_CLOSE:DestroyWindow(window);return 0;
    case WM_DESTROY:
        if(settings.font)DeleteObject(settings.font);if(settings.brush)DeleteObject(settings.brush);
        settings.window=NULL;settings.font=NULL;settings.brush=NULL;return 0;
    case WM_SETTINGCHANGE:case WM_THEMECHANGED:colors();return 0;
    case WM_DPICHANGED:{
        DpiChange change={settings.dpi,HIWORD(wp)};HFONT old=settings.font;settings.dpi=change.new_dpi;
        settings.font=CreateFontA(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,"Segoe UI");
        EnumChildWindows(window,scale_child,(LPARAM)&change);const RECT *r=(const RECT*)lp;
        SetWindowPos(window,NULL,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
        if(old)DeleteObject(old);return 0;
    }
    case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT:case WM_CTLCOLORBTN:
        SetTextColor((HDC)wp,settings.foreground);SetBkColor((HDC)wp,settings.background);return (LRESULT)settings.brush;
    case WM_ERASEBKGND:{RECT r;GetClientRect(window,&r);FillRect((HDC)wp,&r,settings.brush?settings.brush:(HBRUSH)(COLOR_WINDOW+1));return 1;}
    }
    return DefWindowProcA(window,message,wp,lp);
}
typedef struct {
    char renderer[128],version[96],gl[24];
    int vcpu,memory,width,height,hz;
    bool has_log;
} AppliedInfo;
static void clean_text(char *s)
{
    size_t len=strlen(s);
    while(len>0 && ((unsigned char)s[len-1]<=' '))s[--len]='\0';
    for(size_t i=0;i<len;i++)if((unsigned char)s[i]<32 || (unsigned char)s[i]==127)s[i]=' ';
}
static void parse_applied_chunk(const char *buf,AppliedInfo *out)
{
    const char *p=buf;
    while(*p){
        const char *eol=strchr(p,'\n');
        size_t len=eol?(size_t)(eol-p):strlen(p);
        char line[512];
        if(len>=sizeof(line))len=sizeof(line)-1;
        memcpy(line,p,len);line[len]='\0';clean_text(line);
        const char *m=strstr(line,"[shell] Habumi: ");
        if(m){
            int vc=0,mem=0,w=0,h=0;char gl[24]={0};
            if(sscanf(m+sizeof("[shell] Habumi: ")-1,"%d vCPU, %d MB, %dx%d, gl=%23s",&vc,&mem,&w,&h,gl)==5){
                out->vcpu=vc;out->memory=mem;out->width=w;out->height=h;
                snprintf(out->gl,sizeof(out->gl),"%s",gl);
            }
        }
        m=strstr(line,"desktop context ready -- ");
        if(m){
            const char *r=strstr(m,"GL_RENDERER=");
            const char *v=strstr(m,"GL_VERSION=");
            const size_t rprefix=sizeof("GL_RENDERER=")-1;
            const size_t vprefix=sizeof("GL_VERSION=")-1;
            if(r && v && v>r+rprefix){
                size_t rlen=(size_t)(v-(r+rprefix));
                if(rlen>=sizeof(out->renderer))rlen=sizeof(out->renderer)-1;
                memcpy(out->renderer,r+rprefix,rlen);out->renderer[rlen]='\0';clean_text(out->renderer);
            }
            if(v){
                snprintf(out->version,sizeof(out->version),"%s",v+vprefix);clean_text(out->version);
            }
        }
        m=strstr(line,"announced the panel refresh rate to the guest, ");
        if(m){
            int hz=0,w=0,h=0;
            if(sscanf(m+sizeof("announced the panel refresh rate to the guest, ")-1,"%d Hz (%dx%d)",&hz,&w,&h)==3){out->hz=hz;out->width=w;out->height=h;}
        }
        m=strstr(line,"winq: guest resolution -> ");
        if(m){
            int w=0,h=0,hz=0;
            if(sscanf(m+sizeof("winq: guest resolution -> ")-1,"%dx%d at %d Hz",&w,&h,&hz)==3){out->width=w;out->height=h;out->hz=hz;}
        }
        if(!eol)break;
        p=eol+1;
    }
}
static void read_applied_from_log(const char *config_path,AppliedInfo *out)
{
    memset(out,0,sizeof(*out));
    char root[MAX_PATH],log_path[MAX_PATH];
    snprintf(root,sizeof(root),"%s",config_path);
    for(int i=0;i<3;i++){
        char *s1=strrchr(root,'\\'),*s2=strrchr(root,'/');
        char *sep=s1>s2?s1:s2;
        if(!sep)return;
        *sep='\0';
    }
    int n=snprintf(log_path,sizeof(log_path),"%s\\guest\\logs\\shell.log",root);
    if(n<=0 || (size_t)n>=sizeof(log_path))return;
    HANDLE file=CreateFileA(log_path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE)return;
    LARGE_INTEGER size;
    if(GetFileSizeEx(file,&size) && size.QuadPart>0){
        const DWORD chunk=65536;
        char *buf=(char*)malloc((size_t)chunk+1);
        if(buf){
            DWORD got=0;
            DWORD to_read=size.QuadPart>chunk?chunk:(DWORD)size.QuadPart;
            if(ReadFile(file,buf,to_read,&got,NULL) && got>0){
                buf[got]='\0';parse_applied_chunk(buf,out);out->has_log=true;
            }
            if(size.QuadPart>chunk){
                LARGE_INTEGER pos;
                pos.QuadPart=size.QuadPart-chunk;
                if(pos.QuadPart<chunk)pos.QuadPart=chunk;
                if(SetFilePointerEx(file,pos,NULL,FILE_BEGIN) && ReadFile(file,buf,chunk,&got,NULL) && got>0){
                    buf[got]='\0';parse_applied_chunk(buf,out);
                }
            }
            free(buf);
        }
    }
    CloseHandle(file);
}
void settings_open(HWND owner,const Config *startup,const char *path)
{
    if(settings.window){ShowWindow(settings.window,SW_RESTORE);SetForegroundWindow(settings.window);return;}
    if(!startup || !path || strlen(path)>=MAX_PATH)return;
    memset(&settings,0,sizeof(settings));strcpy(settings.path,path);settings.dpi=GetDpiForWindow(owner);if(!settings.dpi)settings.dpi=96;
    Config saved;config_default(&saved);config_carica(&saved,path);
    AppliedInfo applied;read_applied_from_log(path,&applied);
    int configured[]={saved.vcpu,saved.memoria,saved.larghezza,saved.altezza,saved.hz,saved.hz_batteria,saved.densita};
    int running[]={startup->vcpu,startup->memoria,startup->larghezza,startup->altezza,startup->hz,startup->hz_batteria,startup->densita};
    WNDCLASSA wc={0};wc.lpfnWndProc=procedure;wc.hInstance=GetModuleHandleA(NULL);wc.hCursor=LoadCursor(NULL,IDC_ARROW);wc.lpszClassName="HabumiSettings";RegisterClassA(&wc);
    RECT rect={0,0,px(500),px(585)};AdjustWindowRectEx(&rect,WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU,FALSE,0);
    settings.window=CreateWindowExA(WS_EX_CONTROLPARENT,wc.lpszClassName,"Habumi - Settings",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU,
        CW_USEDEFAULT,CW_USEDEFAULT,rect.right-rect.left,rect.bottom-rect.top,owner,NULL,wc.hInstance,NULL);
    if(!settings.window)return;
    settings.font=CreateFontA(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,"Segoe UI");colors();
    control("STATIC","Settings",0,0,16,12,460,25);
    control("STATIC","Close and reopen Habumi to apply saved values.",0,0,16,43,460,22);
    control("STATIC","Graphics: native Vulkan (fixed backend in this build).",0,0,16,70,460,35);
    control("STATIC","Setting",0,0,16,115,180,20);control("STATIC","Saved",0,0,224,115,80,20);control("STATIC","Startup config",0,0,340,115,145,20);
    for(int i=0;i<7;i++){
        char text[32];snprintf(settings.initial[i],32,"%d",configured[i]);snprintf(text,32,"%d",running[i]);
        control("STATIC",labels[i],0,0,16,147+i*32,200,23);
        settings.field[i]=control("EDIT",settings.initial[i],WS_TABSTOP|ES_AUTOHSCROLL|ES_NUMBER,SETTINGS_FIELD+i,224,142+i*32,90,26);
        SendMessageA(settings.field[i],EM_SETLIMITTEXT,10,0);control("STATIC",text,0,0,340,147+i*32,130,23);
    }
    strcpy(settings.initial[7],saved.audio?"on":"off");strcpy(settings.initial[8],saved.scala_guest?"yes":"no");
    settings.audio=control("BUTTON","Audio",WS_TABSTOP|BS_AUTOCHECKBOX,SETTINGS_AUDIO,16,377,130,24);
    settings.scale=control("BUTTON","Scale guest to Windows DPI",WS_TABSTOP|BS_AUTOCHECKBOX,SETTINGS_SCALE,164,377,315,24);
    SendMessageA(settings.audio,BM_SETCHECK,saved.audio?BST_CHECKED:BST_UNCHECKED,0);SendMessageA(settings.scale,BM_SETCHECK,saved.scala_guest?BST_CHECKED:BST_UNCHECKED,0);
    char applied_gpu[256],applied_disp[256];
    snprintf(applied_gpu,sizeof(applied_gpu),"Applied GPU (log): %s",applied.renderer[0]?applied.renderer:"unavailable");
    if(applied.width>0 && applied.height>0){
        if(applied.hz>0)
            snprintf(applied_disp,sizeof(applied_disp),"Applied display (log): %dx%d @ %d Hz | %d vCPU, %d MiB, gl=%s",applied.width,applied.height,applied.hz,applied.vcpu,applied.memory,applied.gl[0]?applied.gl:"?");
        else
            snprintf(applied_disp,sizeof(applied_disp),"Applied display (log): %dx%d | %d vCPU, %d MiB, gl=%s",applied.width,applied.height,applied.vcpu,applied.memory,applied.gl[0]?applied.gl:"?");
    }else{
        snprintf(applied_disp,sizeof(applied_disp),"Applied display (log): unavailable");
    }
    control("STATIC",applied_gpu,0,0,16,408,468,36);
    control("STATIC",applied_disp,0,0,16,448,468,24);
    control("STATIC","0 keeps automatic/default behavior. Applied values are read from guest\\logs\\shell.log; Startup config is the requested configuration.",0,0,16,478,466,42);
    settings.message=control("STATIC","",0,0,16,524,295,48);
    control("BUTTON","Save",WS_TABSTOP|BS_DEFPUSHBUTTON,SETTINGS_SAVE,320,540,75,28);control("BUTTON","Close",WS_TABSTOP,SETTINGS_CLOSE,405,540,75,28);
    ShowWindow(settings.window,SW_SHOW);SetFocus(settings.field[0]);
}
bool settings_message(MSG *message)
{return settings.window && IsDialogMessageA(settings.window,message);}
