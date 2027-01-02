#include "platform/windows/calendar/calendar_todo_ui.h"
#include "core/ui/motion.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/text_util.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/ui_font.h"
#include "platform/windows/widget_ui/direct_write_text.h"
#include "platform/windows/widget_ui/direct_write_edit.h"
#include "platform/windows/calendar/calendar_css_shadow.h"
#include "platform/windows/rounded_window_surface.h"
#include "platform/windows/material/widget_material_runtime.h"
#include <objidl.h>
#include <gdiplus.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <imm.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
namespace lume::platform::windows::todo_ui {
namespace {
constexpr wchar_t kComposing[]=L"LumeTodoImeComposing";
constexpr wchar_t kOpenPicker[]=L"LumeTodoOpenPicker";
constexpr UINT kPresentSurface=WM_APP+542;
constexpr UINT_PTR kMaterialSubclass=0x544f444f,kCaretTimer=0x544f444f;
constexpr UINT_PTR kFirstFrameTimer=0x544f4450;
constexpr UINT_PTR kEntryTimer=0x544f4451,kExitTimer=0x544f4452;
bool Animate(bool picker) {
    BOOL effects=TRUE,menus=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&effects,0);
    if(picker)SystemParametersInfoW(SPI_GETMENUANIMATION,0,&menus,0);
    return effects&&menus;
}
LRESULT CALLBACK ControlProc(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR target) {
    // A real second click deactivates the popup *before* BN_CLICKED. Consume
    // that press while the button still knows which picker it opened.
    if(m==WM_MOUSEACTIVATE&&HIWORD(lp)==WM_LBUTTONDOWN){
        const auto picker=static_cast<HWND>(GetPropW(w,kOpenPicker));
        if(picker&&IsWindowVisible(picker)&&GetWindow(picker,GW_OWNER)==reinterpret_cast<HWND>(target)){
            SendMessageW(picker,WM_CLOSE,0,0);
            return MA_ACTIVATEANDEAT;
        }
    }
    // Request before dispatch: a key handler can synchronously destroy its owner.
    switch(m) {
    case WM_PAINT:case WM_SETTEXT:case WM_SETFONT:case WM_ENABLE:case WM_SHOWWINDOW:
    case WM_SETFOCUS:case WM_KILLFOCUS:
    case WM_LBUTTONDOWN:case WM_LBUTTONUP:case WM_MOUSEWHEEL:case WM_HSCROLL:case WM_VSCROLL:
    case EM_SETSEL:case EM_REPLACESEL:case WM_CUT:case WM_PASTE:case WM_CLEAR:case WM_UNDO:
    case BM_SETCHECK:case BM_SETSTATE:
        SendMessageW(reinterpret_cast<HWND>(target),SurfaceChangedMessage,m,reinterpret_cast<LPARAM>(w));break;
    case WM_MOUSEMOVE:
        if(wp&MK_LBUTTON)SendMessageW(reinterpret_cast<HWND>(target),SurfaceChangedMessage,m,reinterpret_cast<LPARAM>(w));
        break;
    default:break;
    }
    if(m==WM_IME_STARTCOMPOSITION)SetPropW(w,kComposing,reinterpret_cast<HANDLE>(1));
    if(m==WM_IME_ENDCOMPOSITION)RemovePropW(w,kComposing);
    if(m==WM_MOUSEACTIVATE||m==WM_LBUTTONDOWN)
        SendMessageW(reinterpret_cast<HWND>(target),MouseMessage,m,reinterpret_cast<LPARAM>(w));
    if(m==WM_SETFOCUS)SendMessageW(reinterpret_cast<HWND>(target),FocusMessage,0,reinterpret_cast<LPARAM>(w));
    if(m==WM_GETDLGCODE)return DefSubclassProc(w,m,wp,lp)|DLGC_WANTALLKEYS;
    if(m==WM_KEYDOWN&&!Composing(w)) {
        if(wp=='A'&&GetKeyState(VK_CONTROL)<0){wchar_t kind[16]{};GetClassNameW(w,kind,16);if(lstrcmpiW(kind,L"EDIT")==0){SendMessageW(w,EM_SETSEL,0,-1);return 0;}}
        if(wp==VK_TAB||wp==VK_ESCAPE||wp==VK_RETURN||wp==VK_LEFT||wp==VK_RIGHT||wp==VK_UP||wp==VK_DOWN||wp==VK_HOME||wp==VK_END)
            if(SendMessageW(reinterpret_cast<HWND>(target),KeyMessage,wp,reinterpret_cast<LPARAM>(w)))return 0;
    }
    if(m==WM_CHAR&&!Composing(w)) {
        if(wp==VK_TAB||wp==VK_ESCAPE)return 0;
        if(wp==VK_RETURN && !(GetWindowLongPtrW(w,GWL_STYLE)&ES_MULTILINE))return 0;
    }
    if(m==WM_NCDESTROY){RemovePropW(w,kComposing);RemoveWindowSubclass(w,ControlProc,id);}
    return DefSubclassProc(w,m,wp,lp);
}
COLORREF Rgb(int rgb){return RGB((rgb>>16)&255,(rgb>>8)&255,rgb&255);}
Gdiplus::Color Color(COLORREF color){return Gdiplus::Color(255,GetRValue(color),GetGValue(color),GetBValue(color));}
void Rounded(HDC dc,RECT rect,float diameter,COLORREF fill,COLORREF border=CLR_INVALID,BYTE opacity=255,BYTE borderOpacity=255) {
    Gdiplus::Graphics graphics(dc);graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const float inset=border==CLR_INVALID?0.f:.5f;
    const float x=static_cast<float>(rect.left)+inset,y=static_cast<float>(rect.top)+inset;
    const float w=static_cast<float>(rect.right-rect.left)-2*inset,h=static_cast<float>(rect.bottom-rect.top)-2*inset;
    diameter=std::min({diameter,w,h});
    Gdiplus::GraphicsPath path;
    path.AddArc(x,y,diameter,diameter,180,90);path.AddArc(x+w-diameter,y,diameter,diameter,270,90);
    path.AddArc(x+w-diameter,y+h-diameter,diameter,diameter,0,90);path.AddArc(x,y+h-diameter,diameter,diameter,90,90);path.CloseFigure();
    if(fill!=CLR_INVALID){Gdiplus::SolidBrush brush(Gdiplus::Color(opacity,GetRValue(fill),GetGValue(fill),GetBValue(fill)));graphics.FillPath(&brush,&path);}
    if(border!=CLR_INVALID){Gdiplus::Pen pen(Gdiplus::Color(borderOpacity,GetRValue(border),GetGValue(border),GetBValue(border)),1.f);graphics.DrawPath(&pen,&path);}
}
// Original calendar-todos.css and todo.css input material values. EDIT HWNDs
// retain input/selection/IME; the two matte passes carry these CSS alpha values.
struct InputMaterial {COLORREF fill=RGB(0,0,0);BYTE alpha=0,border=0;float radius=0;};
InputMaterial InputStyle(HWND control) {
    switch(GetDlgCtrlID(control)) {
    case 101:case 105:return {RGB(0,0,0),26,56,7.f};
    case 205:case 206:return {RGB(255,255,255),18,64,4.f};
    case 210:return {RGB(255,255,255),20,64,6.f};
    default:return {};
    }
}
}
// The native HWND tree remains the input/IME/accessibility tree. Only its pixels
// are flattened; the independent runtime lease owns the captured glass beneath.
struct Surface::MaterialLayer {
    Surface& surface;
    HWND window=nullptr;
    HWND shadow=nullptr;
    int shadowWidth=0,shadowHeight=0;
    WidgetMaterialRuntime runtime;
    bool pending=false,glass=false,failed=false,caretVisible=true,presenting=false;
    bool showRequested=false;
    HWND initialFocus=nullptr;
    HWND caretWindow=nullptr;
    UINT caretInterval=0;
    explicit MaterialLayer(Surface& value):surface(value){}
    ~MaterialLayer(){Detach();}
    struct Dib {
        HDC dc=nullptr;HBITMAP bitmap=nullptr;HGDIOBJ old=nullptr;std::uint32_t* pixels=nullptr;
        const int width,height;
        Dib(int w,int h):width(w),height(h) {
            dc=CreateCompatibleDC(nullptr);if(!dc)return;
            BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;
            info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
            void* bits=nullptr;bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
            if(bitmap){old=SelectObject(dc,bitmap);pixels=static_cast<std::uint32_t*>(bits);}
        }
        ~Dib(){if(old)SelectObject(dc,old);if(bitmap)DeleteObject(bitmap);if(dc)DeleteDC(dc);}
        bool PresentTo(HWND target,float opacity=1.f) const {
            POINT origin{};SIZE size{width,height};
            BLENDFUNCTION blend{AC_SRC_OVER,0,static_cast<BYTE>(std::lround(255.f*opacity)),AC_SRC_ALPHA};
            return UpdateLayeredWindow(target,nullptr,nullptr,&size,dc,&origin,0,&blend,ULW_ALPHA)!=FALSE;
        }
    };
    // Native form has many owner-drawn controls; repainting all of them for
    // every text edit costs tens of milliseconds. Keep the form without the
    // active edit cached and only repaint that edit while typing.
    std::unique_ptr<Dib> backBuffer,frameBuffer;
    int cacheWidth=0,cacheHeight=0;
    HWND cacheEdit=nullptr,editSource=nullptr;
    RECT cacheEditRect{};
    bool fullDirty=true,editDirty=false;
    static bool IsEdit(HWND w){wchar_t kind[16]{};return w&&GetClassNameW(w,kind,16)&&lstrcmpiW(kind,L"EDIT")==0;}
    HWND FocusEdit() const {
        if(!window)return nullptr;
        const HWND focus=GetFocus();
        if(!focus||!IsChild(window,focus)||!IsWindowVisible(focus)||!IsWindowEnabled(focus)||!IsEdit(focus))return nullptr;
        return focus;
    }
    RECT EditClientRect(HWND edit) const {
        RECT r{};GetWindowRect(edit,&r);POINT p{r.left,r.top};ScreenToClient(window,&p);
        RECT c{};GetClientRect(edit,&c);
        return {p.x,p.y,p.x+c.right,p.y+c.bottom};
    }
    using Motion=ui::MotionValue;
    struct Transition {
        Motion amount;
        std::unique_ptr<Dib> image,frame;
        bool picker=false,above=false;
        int radius=0;
        float pivotX=.5f,pivotY=.82f;
        bool DrawSheet(float progress) const {
            const int w=image->width,h=image->height;
            Gdiplus::Bitmap source(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(image->pixels));
            Gdiplus::Bitmap output(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(frame->pixels));
            Gdiplus::Graphics graphics(&output);
            graphics.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            graphics.Clear(Gdiplus::Color(0,0,0,0));
            const float scale=.945f+.055f*progress;
            const Gdiplus::RectF bounds(w*(1-scale)*pivotX,h*(1-scale)*pivotY,w*scale,h*scale);
            return graphics.DrawImage(&source,bounds,0.f,0.f,static_cast<float>(w),static_cast<float>(h),
                                      Gdiplus::UnitPixel)==Gdiplus::Ok;
        }
        void DrawPicker(float progress) const {
            // Clip rows instead of stretching the type. Move the outer border
            // and both rounded corners with the advancing edge of the reveal.
            const int w=image->width,h=image->height;
            const int r=std::min({radius,w/2,h/2});
            const int visible=2*r+static_cast<int>(std::lround((h-2*r)*progress));
            const int top=above?h-visible:0;
            std::fill_n(frame->pixels,static_cast<std::size_t>(w)*h,0u);
            std::copy_n(image->pixels+top*w,visible*w,frame->pixels+top*w);
            for(int i=0;i<r;++i){
                const auto src=image->pixels+(above?i:h-1-i)*w;
                const auto dest=frame->pixels+(above?top+i:visible-1-i)*w;
                if(i==0)std::copy_n(src,w,dest);
                else {std::copy_n(src,r,dest);std::copy_n(src+w-r,r,dest+w-r);}
            }
        }
        bool Present(HWND target,float progress) {
            if(progress>=1.f)return image->PresentTo(target);
            if(!frame||frame->width!=image->width||frame->height!=image->height)
                frame=std::make_unique<Dib>(image->width,image->height);
            if(!frame->pixels)return false;
            if(picker)DrawPicker(progress);
            else if(!DrawSheet(progress))return false;
            return frame->PresentTo(target,progress);
        }
    };
    HWND trigger=nullptr,exitWindow=nullptr;
    std::optional<POINT> sheetOrigin;
    std::unique_ptr<Transition> entry,exit;
    bool PresentImage(const Dib& image) {
        presenting=true;
        const bool result=image.PresentTo(window);
        presenting=false;
        return result;
    }
    bool PresentEntry(float progress) {
        presenting=true;
        const bool result=entry->Present(window,progress);
        presenting=false;
        return result;
    }
    MaterialLayer* Sheet() const {
        DWORD_PTR data=0;
        const auto owner=GetWindow(window,GW_OWNER);
        if(!trigger||!owner||!GetWindowSubclass(owner,Proc,kMaterialSubclass,&data))return nullptr;
        return reinterpret_cast<MaterialLayer*>(data);
    }
    void Attach(HWND owner) {
        window=owner;
        if(!SetWindowSubclass(window,Proc,kMaterialSubclass,reinterpret_cast<DWORD_PTR>(this))){failed=true;return;}
        if(surface.opaque_){
            if(trigger)SetPropW(trigger,kOpenPicker,window);
            if(auto sheet=Sheet()){
                sheet->StopExit();
                sheet->FinishEntry();
            }
            return;
        }
        LumeMaterialParameters p{};p.size=sizeof(p);p.owner=window;
        for(HWND ancestor=GetWindow(window,GW_OWNER);ancestor;ancestor=GetWindow(ancestor,GW_OWNER))
            if(GetPropW(ancestor,lume::window_ids::GlassOwnerProp))p.sceneAnchor=ancestor;
        // Popups use the calendar's own material, liquid or frosted.
        p.frosted=surface.preferences_.MaterialChoice()!=calendar::Material::LiquidGlass;  // Solid uses frosted popups.
        p.opticalProfile=1;p.cornerRadius=8.f;p.studioScope=lume::platform::windows::glass_scope::Calendar;
        const auto rgb=surface.preferences_.TextColor().rgb;
        p.lightForeground=299*((rgb>>16)&255)+587*((rgb>>8)&255)+114*(rgb&255)>=128000;
        BOOL animation=TRUE;SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animation,0);
        p.reducedMotion=!animation;
        failed=!runtime.Attach(p);
    }
    void Reveal() {
        if(!showRequested)return;
        showRequested=false;KillTimer(window,kFirstFrameTimer);
        const auto target=window,focus=initialFocus;
        Request();
        // Activation may synchronously close this popup and delete the layer.
        // After ShowWindow only use local HWNDs, never this or Surface.
        ShowWindow(target,SW_SHOW);
        if(IsWindow(target)&&IsWindow(focus)&&IsChild(target,focus)&&IsWindowEnabled(focus))SetFocus(focus);
    }
    void Show(HWND focus) {
        initialFocus=focus;showRequested=true;fullDirty=true;
        if(surface.opaque_){Refresh();return;}
        // Initialization can publish several non-ready statuses. None is a
        // reason to expose the legacy opaque panel before the glass first frame.
        if(!SetTimer(window,kFirstFrameTimer,3000,nullptr)){failed=true;runtime.Detach();}
        Refresh();
    }
    void Detach() {
        if(window&&trigger&&GetPropW(trigger,kOpenPicker)==window)RemovePropW(trigger,kOpenPicker);
        StopEntry();StopExit();
        if(shadow){DestroyWindow(shadow);shadow=nullptr;}
        if(window){KillTimer(window,kCaretTimer);KillTimer(window,kFirstFrameTimer);RemovePropW(window,L"LumeTodoGlassActive");RemoveWindowSubclass(window,Proc,kMaterialSubclass);}
        window=nullptr;showRequested=false;initialFocus=nullptr;runtime.Detach();
        cacheEdit=nullptr;editSource=nullptr;cacheEditRect={};fullDirty=true;editDirty=false;
        backBuffer.reset();frameBuffer.reset();cacheWidth=cacheHeight=0;
    }
    void Request(bool resetCaret=false) {
        if(!window||surface.capturing_)return;
        if(resetCaret)caretVisible=true;
        fullDirty=true;
        if(!pending){pending=true;PostMessageW(window,kPresentSurface,0,0);}
    }
    void RequestEdit(HWND source,bool resetCaret) {
        if(!window||surface.capturing_)return;
        if(resetCaret)caretVisible=true;
        editDirty=true;editSource=source;
        if(!pending){pending=true;PostMessageW(window,kPresentSurface,0,0);}
    }
    void Caret() {
        HWND focus=GetFocus();wchar_t kind[16]{};
        if(focus)GetClassNameW(focus,kind,16);
        const bool editable=glass&&IsWindowVisible(window)&&IsChild(window,focus)&&
            lstrcmpiW(kind,L"EDIT")==0&&!Composing(focus);
        const auto blink=GetCaretBlinkTime();
        const UINT interval=editable&&blink&&blink!=INFINITE?std::max(250u,blink):0;
        if(focus!=caretWindow||interval!=caretInterval) {
            KillTimer(window,kCaretTimer);caretWindow=focus;caretInterval=interval;caretVisible=true;
            if(interval)SetTimer(window,kCaretTimer,interval,nullptr);
        }
    }
    void Fallback() {
        StopEntry();StopExit();
        if(shadow)ShowWindow(shadow,SW_HIDE);
        glass=false;KillTimer(window,kCaretTimer);caretInterval=0;
        RemovePropW(window,L"LumeTodoGlassActive");
        const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
        if(style&WS_EX_LAYERED) {
            SetWindowLongPtrW(window,GWL_EXSTYLE,style&~WS_EX_LAYERED);
            SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
            ConfigureRoundedWindow(window,8.f*surface.dpi/96.f);
            RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
        }
        if(surface.opaque_){const MARGINS margins{};DwmExtendFrameIntoClientArea(window,&margins);}
    }
    void Print(HWND current,HDC dc,HWND skip=nullptr) {
        RECT client{};GetClientRect(current,&client);
        const int state=SaveDC(dc);
        wchar_t kind[16]{};GetClassNameW(current,kind,16);
        if(lstrcmpiW(kind,L"EDIT")==0&&!surface.opaque_) {
            RECT outer{};GetWindowRect(current,&outer);
            POINT origin{};ClientToScreen(current,&origin);
            RECT frame{0,0,outer.right-outer.left,outer.bottom-outer.top};
            const auto style=InputStyle(current);
            IntersectClipRect(dc,0,0,frame.right,frame.bottom);
            Rounded(dc,frame,std::max(1.f,style.radius*2*surface.dpi/96.f),style.fill,
                    CLR_INVALID,style.alpha);
            const int editState=SaveDC(dc);
            OffsetViewportOrgEx(dc,origin.x-outer.left,origin.y-outer.top,nullptr);
            IntersectClipRect(dc,0,0,client.right,client.bottom);
            SendMessageW(current,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT|PRF_ERASEBKGND);
            RestoreDC(dc,editState);
            // Editor title/notes frames include padding and are drawn by the
            // form. Picker fields replace the opaque native non-client border.
            if(style.border&&GetDlgCtrlID(current)>=200)
                Rounded(dc,frame,style.radius*2*surface.dpi/96.f,CLR_INVALID,RGB(255,255,255),255,style.border);
        } else {
            IntersectClipRect(dc,0,0,client.right,client.bottom);
            SendMessageW(current,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT|PRF_ERASEBKGND);
        }
        for(HWND child=GetWindow(current,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
            if(child==skip||!(GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE))continue;
            RECT rect{};GetWindowRect(child,&rect);
            POINT point{rect.left,rect.top};ScreenToClient(current,&point);
            const int childState=SaveDC(dc);
            OffsetViewportOrgEx(dc,point.x,point.y,nullptr);
            Print(child,dc,skip);RestoreDC(dc,childState);
        }
        RestoreDC(dc,state);
    }
    void PrintChild(HWND child,HDC dc) {
        RECT rect{};GetWindowRect(child,&rect);
        POINT point{rect.left,rect.top};ScreenToClient(window,&point);
        const int state=SaveDC(dc);
        OffsetViewportOrgEx(dc,point.x,point.y,nullptr);
        Print(child,dc);RestoreDC(dc,state);
    }
    void DrawCaret(HDC dc) {
        if(!caretVisible)return;
        GUITHREADINFO info{};info.cbSize=sizeof(info);
        if(!GetGUIThreadInfo(GetCurrentThreadId(),&info)||!IsChild(window,info.hwndCaret)||
           info.hwndCaret!=GetFocus()||Composing(info.hwndCaret))return;
        RECT rect=info.rcCaret;
        MapWindowPoints(info.hwndCaret,window,reinterpret_cast<POINT*>(&rect),2);
        // Match the form viewport clip while its native EDIT is partly hidden.
        for(HWND parent=info.hwndCaret;parent&&parent!=window;parent=GetParent(parent)) {
            RECT clip{};GetClientRect(parent,&clip);MapWindowPoints(parent,window,reinterpret_cast<POINT*>(&clip),2);
            if(!IntersectRect(&rect,&rect,&clip))return;
        }
        auto brush=CreateSolidBrush(surface.foreground);FillRect(dc,&rect,brush);DeleteObject(brush);
    }
    int CornerEdge(int width,int height) const {
        const float radius=std::min({surface.opaqueRadius_*surface.dpi/96.f,width*.5f,height*.5f});
        return radius>0.f?std::min({width,height,std::max(1,static_cast<int>(std::ceil(radius)))}):0;
    }
    void RoundOpaque(Dib& image) {
        const int width=image.width,height=image.height;
        const float radius=std::min({surface.opaqueRadius_*surface.dpi/96.f,width*.5f,height*.5f});
        const int edge=CornerEdge(width,height);
        for(int y=0;y<height;++y){
            auto* row=image.pixels+static_cast<std::size_t>(y)*width;
            const bool cornerRow=edge>0&&(y<edge||y>=height-edge);
            for(int x=0;x<width;++x){
                if(!cornerRow||(x>=edge&&x<width-edge)){row[x]=(row[x]&0x00FFFFFFu)|0xFF000000u;continue;}
                const float dx=std::max({radius-(x+.5f),x+.5f-(width-radius),0.f});
                const float dy=std::max({radius-(y+.5f),y+.5f-(height-radius),0.f});
                const auto alpha=static_cast<unsigned>(std::lround(255.f*std::clamp(radius+.5f-std::hypot(dx,dy),0.f,1.f)));
                if(alpha==255){row[x]=(row[x]&0x00FFFFFFu)|0xFF000000u;continue;}
                if(!alpha){row[x]=0;continue;}
                const auto pixel=row[x];
                const auto red=(((pixel>>16)&255u)*alpha+127)/255;
                const auto green=(((pixel>>8)&255u)*alpha+127)/255;
                const auto blue=((pixel&255u)*alpha+127)/255;
                row[x]=(alpha<<24)|(red<<16)|(green<<8)|blue;
            }
        }
    }
    void CopyBackRect(const RECT& r,int width,int height) {
        const int left=std::clamp<int>(r.left,0,width),right=std::clamp<int>(r.right,0,width);
        const int top=std::clamp<int>(r.top,0,height),bottom=std::clamp<int>(r.bottom,0,height);
        const std::size_t bytes=static_cast<std::size_t>(std::max(0,right-left))*sizeof(std::uint32_t);
        if(!bytes)return;
        for(int y=top;y<bottom;++y)
            std::memcpy(frameBuffer->pixels+static_cast<std::size_t>(y)*width+left,
                backBuffer->pixels+static_cast<std::size_t>(y)*width+left,bytes);
    }
    void ResetCornerPixels(int width,int height) {
        const int edge=CornerEdge(width,height);if(!edge)return;
        const std::size_t bytes=static_cast<std::size_t>(edge)*sizeof(std::uint32_t);
        for(int y=0;y<height;++y){
            if(y>=edge&&y<height-edge)continue;
            for(const int x:{0,width-edge}){
                const std::size_t offset=static_cast<std::size_t>(y)*width+x;
                std::memcpy(frameBuffer->pixels+offset,backBuffer->pixels+offset,bytes);
            }
        }
    }
    std::unique_ptr<Dib> CaptureOpaque() {
        RECT rect{};GetClientRect(window,&rect);
        const int width=rect.right,height=rect.bottom;if(width<=0||height<=0)return {};
        auto image=std::make_unique<Dib>(width,height);if(!image->pixels)return {};
        surface.capturing_=true;Print(window,image->dc);DrawCaret(image->dc);
        // This capture painted the complete native tree. Consume the same
        // update regions together, otherwise each invalid child queues a new
        // whole-sheet capture before Windows can dispatch animation timers.
        RedrawWindow(window,nullptr,nullptr,RDW_VALIDATE|RDW_NOERASE|RDW_NOFRAME|RDW_ALLCHILDREN);
        surface.capturing_=false;GdiFlush();
        RoundOpaque(*image);
        return image;
    }
    bool Above() const {
        RECT anchor{},bounds{};
        return trigger&&GetWindowRect(trigger,&anchor)&&GetWindowRect(window,&bounds)&&
            bounds.top+bounds.bottom<anchor.top+anchor.bottom;
    }
    void StopEntry() {
        if(window&&entry)KillTimer(window,kEntryTimer);
        entry.reset();
    }
    void FinishEntry() {
        if(!entry)return;
        auto image=std::move(entry->image);
        StopEntry();
        if(image&&!PresentImage(*image)){failed=true;Fallback();}
    }
    void EntryFrame() {
        if(!entry)return;
        const auto now=Motion::Clock::now();
        if(!entry->amount.Active(now)||!PresentEntry(entry->amount.Value(now)))FinishEntry();
    }
    bool PresentOpaque() {
        RECT rect{};GetClientRect(window,&rect);
        const int width=rect.right,height=rect.bottom;if(width<=0||height<=0)return false;
        const bool wantFull=fullDirty,wantEdit=editDirty;
        const HWND source=editSource;
        fullDirty=false;editDirty=false;editSource=nullptr;
        const HWND focused=FocusEdit();
        const bool sized=backBuffer&&frameBuffer&&cacheWidth==width&&cacheHeight==height;
        bool fast=!wantFull&&wantEdit&&sized&&!entry&&!showRequested&&!exit&&
            cacheEdit&&IsWindow(cacheEdit)&&IsChild(window,cacheEdit)&&source==cacheEdit&&focused==cacheEdit;
        if(fast){
            const RECT now=EditClientRect(cacheEdit);
            if(!EqualRect(&now,&cacheEditRect))fast=false;
        }
        // Typing only changes the focused edit. Restore its cached rectangle
        // from the form captured without the edit, repaint that control alone
        // and upload the updated frame instead of recapturing the whole sheet.
        if(fast){
            CopyBackRect(cacheEditRect,width,height);
            ResetCornerPixels(width,height);
            surface.capturing_=true;
            PrintChild(cacheEdit,frameBuffer->dc);
            DrawCaret(frameBuffer->dc);
            RedrawWindow(cacheEdit,nullptr,nullptr,RDW_VALIDATE|RDW_NOERASE|RDW_NOFRAME);
            surface.capturing_=false;GdiFlush();
            RoundOpaque(*frameBuffer);
            const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
            if(!(style&WS_EX_LAYERED))SetWindowLongPtrW(window,GWL_EXSTYLE,style|WS_EX_LAYERED);
            return PresentImage(*frameBuffer);
        }
        if(!sized){
            backBuffer=std::make_unique<Dib>(width,height);
            frameBuffer=std::make_unique<Dib>(width,height);
            if(!backBuffer->pixels||!frameBuffer->pixels){backBuffer.reset();frameBuffer.reset();cacheWidth=cacheHeight=0;cacheEdit=nullptr;return false;}
            cacheWidth=width;cacheHeight=height;
        }
        cacheEdit=focused;
        cacheEditRect=cacheEdit?EditClientRect(cacheEdit):RECT{};
        surface.capturing_=true;
        Print(window,backBuffer->dc,cacheEdit);
        std::memcpy(frameBuffer->pixels,backBuffer->pixels,static_cast<std::size_t>(width)*height*sizeof(std::uint32_t));
        if(cacheEdit)PrintChild(cacheEdit,frameBuffer->dc);
        DrawCaret(frameBuffer->dc);
        // Print already painted the whole native tree. Consume the pending
        // child paints here so they do not schedule a second whole capture.
        RedrawWindow(window,nullptr,nullptr,RDW_VALIDATE|RDW_NOERASE|RDW_NOFRAME|RDW_ALLCHILDREN);
        surface.capturing_=false;GdiFlush();
        RoundOpaque(*frameBuffer);
        const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
        if(!(style&WS_EX_LAYERED))SetWindowLongPtrW(window,GWL_EXSTYLE,style|WS_EX_LAYERED);
        if(showRequested&&surface.Light()&&Animate(trigger!=nullptr)&&SetTimer(window,kEntryTimer,15,nullptr)){
            entry=std::make_unique<Transition>();
            entry->picker=trigger!=nullptr;
            entry->above=Above();
            entry->radius=Px(surface.opaqueRadius_,surface.dpi);
            if(!trigger&&sheetOrigin){
                auto point=*sheetOrigin;
                if(ScreenToClient(window,&point)){
                    entry->pivotX=std::clamp(static_cast<float>(point.x)/width,0.f,1.f);
                    entry->pivotY=std::clamp(static_cast<float>(point.y)/height,0.f,1.f);
                }
            }
            entry->amount.Snap(.06f);
            entry->amount.Retarget(1.f,Motion::Clock::now(),Motion::Duration(trigger?180:205));
        }
        if(!entry)return PresentImage(*frameBuffer);
        auto image=std::make_unique<Dib>(width,height);
        if(!image->pixels)return false;
        std::memcpy(image->pixels,frameBuffer->pixels,static_cast<std::size_t>(width)*height*sizeof(std::uint32_t));
        entry->image=std::move(image);
        EntryFrame();
        return !failed;
    }
    void StopExit() {
        if(window&&exit)KillTimer(window,kExitTimer);
        if(exitWindow&&GetWindow(exitWindow,GW_OWNER)==window)DestroyWindow(exitWindow);
        exitWindow=nullptr;
        exit.reset();
    }
    void ExitFrame() {
        if(!exit)return;
        const auto now=Motion::Clock::now();
        if(!IsWindowVisible(window)||!IsWindow(exitWindow)||!exit->amount.Active(now)||
           !exit->Present(exitWindow,exit->amount.Value(now)))StopExit();
    }
    // The actual picker and its controls close synchronously. Only the sheet
    // owns this noninteractive snapshot, so a new picker can replace it at once.
    void StartExit(const RECT& bounds,std::unique_ptr<Transition> snapshot,float progress) {
        StopExit();
        WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpfnWndProc=ShadowProc;wc.lpszClassName=L"LumeTodoPickerExit";
        if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
        exitWindow=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            wc.lpszClassName,L"",WS_POPUP,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
            window,nullptr,wc.hInstance,nullptr);
        if(!exitWindow)return;
        window_layer::Register(exitWindow,window_layer::Kind::Popup,window);
        exit=std::move(snapshot);
        if(!exit->Present(exitWindow,progress)||!SetTimer(window,kExitTimer,15,nullptr)){StopExit();return;}
        exit->amount.Snap(progress);
        exit->amount.Retarget(0.f,Motion::Clock::now(),Motion::Duration(100));
        ShowWindow(exitWindow,SW_SHOWNOACTIVATE);
    }
    void DismissPicker() {
        if(!trigger||!window||failed||!IsWindowVisible(window)||!Animate(true))return;
        const auto sheet=Sheet();
        RECT bounds{};
        if(!sheet||!IsWindowVisible(sheet->window)||!GetWindowRect(window,&bounds))return;
        const float progress=entry?entry->amount.Value(Motion::Clock::now()):1.f;
        StopEntry();
        auto snapshot=std::make_unique<Transition>();
        snapshot->picker=true;snapshot->above=Above();snapshot->radius=Px(surface.opaqueRadius_,surface.dpi);
        snapshot->image=CaptureOpaque();
        if(snapshot->image)sheet->StartExit(bounds,std::move(snapshot),progress);
    }
    bool Present() {
        RECT rect{};GetClientRect(window,&rect);
        const int width=rect.right,height=rect.bottom;if(width<=0||height<=0)return false;
        Dib black(width,height),white(width,height);
        if(!black.pixels||!white.pixels)return false;
        surface.capturing_=true;
        surface.matte_=RGB(0,0,0);PatBlt(black.dc,0,0,width,height,BLACKNESS);Print(window,black.dc);DrawCaret(black.dc);
        surface.matte_=RGB(255,255,255);PatBlt(white.dc,0,0,width,height,WHITENESS);Print(window,white.dc);DrawCaret(white.dc);
        surface.capturing_=false;GdiFlush();
        const float radius=std::min({8.f*surface.dpi/96.f,width*.5f,height*.5f});
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            const auto index=static_cast<std::size_t>(y)*width+x;
            const auto b=black.pixels[index],w=white.pixels[index];
            // For each channel: white-black = 255*(1-alpha). Take the largest
            // coverage to absorb rounding differences and keep premultiplied RGB valid.
            int alpha=0;
            for(int shift:{0,8,16})alpha=std::max(alpha,255-static_cast<int>((w>>shift)&255)+static_cast<int>((b>>shift)&255));
            alpha=std::clamp(alpha,0,255);
            const float inset=surface.popoverShadow_?CalendarCssInsetCoverage(x+.5f,y+.5f,
                static_cast<float>(width),static_cast<float>(height),surface.dpi/96.f):0.f;
            const int insetAlpha=static_cast<int>(std::lround(inset*255));
            // The inset belongs below foreground content. Black-pass RGB and
            // alpha already encode the foreground; compose white underneath.
            const int underlying=(insetAlpha*(255-alpha)+127)/255;
            alpha+=underlying;
            const float dx=std::max({radius-(x+.5f),x+.5f-(width-radius),0.f});
            const float dy=std::max({radius-(y+.5f),y+.5f-(height-radius),0.f});
            const float coverage=std::clamp(radius+.5f-std::hypot(dx,dy),0.f,1.f);
            auto pixel=static_cast<std::uint32_t>(std::lround(alpha*coverage))<<24;
            for(int shift:{0,8,16})pixel|=static_cast<std::uint32_t>(std::lround(std::min(static_cast<int>((b>>shift)&255)+underlying,alpha)*coverage))<<shift;
            // A one-bit alpha floor keeps empty interior regions hit-testable;
            // it does not dim text or apply whole-window constant opacity.
            if(coverage==1.f&&alpha==0)pixel=0x01000000u;
            black.pixels[index]=pixel;
        }
        const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
        if(!(style&WS_EX_LAYERED))SetWindowLongPtrW(window,GWL_EXSTYLE,style|WS_EX_LAYERED);
        POINT origin{};SIZE size{width,height};BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        return UpdateLayeredWindow(window,nullptr,nullptr,&size,black.dc,&origin,0,&blend,ULW_ALPHA)!=FALSE;
    }
    static LRESULT CALLBACK ShadowProc(HWND w,UINT m,WPARAM wp,LPARAM lp) {
        if(m==WM_NCHITTEST)return HTTRANSPARENT;
        if(m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
        return DefWindowProcW(w,m,wp,lp);
    }
    void UpdateShadow() {
        if(!surface.popoverShadow_)return;
        if(!IsWindowVisible(window)){if(shadow)ShowWindow(shadow,SW_HIDE);return;}
        RECT rect{};GetWindowRect(window,&rect);
        const int width=rect.right-rect.left,height=rect.bottom-rect.top;
        if(!shadow) {
            WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);
            wc.lpfnWndProc=ShadowProc;wc.lpszClassName=L"LumeTodoCssShadow";
            RegisterClassW(&wc);
            // Both flags also exclude this helper from GlassScene capture.
            shadow=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
                wc.lpszClassName,L"",WS_POPUP,0,0,0,0,window,nullptr,wc.hInstance,nullptr);
            if(shadow)window_layer::Register(shadow,window_layer::Kind::Popup,window);
        }
        if(!shadow)return;
        const bool firstPresentation=shadowWidth==0;
        const int padding=static_cast<int>(std::ceil(36.f*surface.dpi/96.f))+
            static_cast<int>(std::ceil(8.f*surface.dpi/96.f))+1;
        if(width!=shadowWidth||height!=shadowHeight) {
            const auto bitmap=MakeCalendarCssShadow(width,height,surface.dpi/96.f);
            Dib dib(bitmap.width,bitmap.height);if(!dib.pixels)return;
            std::copy(bitmap.pixels.begin(),bitmap.pixels.end(),dib.pixels);
            POINT source{},destination{rect.left-padding,rect.top-padding};
            SIZE size{bitmap.width,bitmap.height};BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
            if(!UpdateLayeredWindow(shadow,nullptr,&destination,&size,dib.dc,&source,0,&blend,ULW_ALPHA))return;
            shadowWidth=width;shadowHeight=height;
        }
        SetWindowPos(shadow,window,rect.left-padding,rect.top-padding,0,0,
            SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW|(firstPresentation?0:SWP_NOZORDER));
    }
    void Refresh() {
        pending=false;
        if(!window)return;
        if(failed){Fallback();Reveal();return;}
        if(surface.opaque_){
            glass=true;Caret();
            if(!PresentOpaque()){failed=true;Fallback();}
            Reveal();return;
        }
        if(runtime.State()!=WidgetMaterialState::Ready) {
            if(runtime.Status().failed){failed=true;runtime.Detach();Fallback();Reveal();}
            return;
        }
        glass=true;Caret();
        if(Present()){
            SetPropW(window,L"LumeTodoGlassActive",reinterpret_cast<HANDLE>(1));
            if(IsWindowVisible(window))UpdateShadow();
            Reveal();
        }
        else {failed=true;runtime.Detach();Fallback();Reveal();}
    }
    static LRESULT CALLBACK Proc(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
        auto& self=*reinterpret_cast<MaterialLayer*>(data);
        if(m==WM_NCDESTROY){RemoveWindowSubclass(w,Proc,id);self.Detach();return DefSubclassProc(w,m,wp,lp);}
        if(m==WM_TIMER&&wp==kEntryTimer){self.EntryFrame();return 0;}
        if(m==WM_TIMER&&wp==kExitTimer){self.ExitFrame();return 0;}
        if(m==WM_SETTINGCHANGE||m==WM_DPICHANGED||m==WM_ENTERSIZEMOVE||
           (m==WM_SHOWWINDOW&&!wp)||(m==WM_ACTIVATEAPP&&!wp)){
            self.FinishEntry();self.StopExit();
        }
        if(m==kPresentSurface){self.Refresh();return 0;}
        if(m==SurfaceChangedMessage){
            const auto source=reinterpret_cast<HWND>(lp);
            // Only the sheet scales its pixels. Picker rows never move, so
            // early clicks and Escape can reverse the reveal without a jump.
            if(!self.trigger&&!self.surface.capturing_&&(wp==WM_LBUTTONDOWN||wp==WM_KEYDOWN||wp==WM_MOUSEWHEEL))
                self.FinishEntry();
            const bool local=wp==WM_PAINT||wp==WM_SETTEXT||wp==WM_SETFONT||wp==EM_SETSEL||wp==EM_REPLACESEL||
                wp==WM_CUT||wp==WM_PASTE||wp==WM_CLEAR||wp==WM_UNDO||wp==WM_LBUTTONDOWN||wp==WM_LBUTTONUP||
                wp==WM_MOUSEMOVE||wp==WM_MOUSEWHEEL||wp==WM_HSCROLL||wp==WM_VSCROLL;
            if(local&&self.IsEdit(source))self.RequestEdit(source,wp!=WM_PAINT);
            else self.Request(wp!=WM_PAINT);
            return 0;
        }
        if(m==LumeMaterialStatusChangedMessage){self.Request();return 0;}
        if(m==WM_TIMER&&wp==kCaretTimer){
            self.caretVisible=!self.caretVisible;
            const auto focus=self.FocusEdit();
            if(self.cacheEdit&&focus==self.cacheEdit)self.RequestEdit(self.cacheEdit,false);
            else self.Request();
            return 0;
        }
        if(m==WM_TIMER&&wp==kFirstFrameTimer){
            KillTimer(w,kFirstFrameTimer);
            if(self.showRequested){self.failed=true;self.runtime.Detach();self.Fallback();self.Reveal();}
            return 0;
        }
        if(!self.surface.capturing_) {
            switch(m) {
            case WM_PAINT:
                if(self.glass){PAINTSTRUCT ps;BeginPaint(w,&ps);EndPaint(w,&ps);self.Request();return 0;}
                break;
            case WM_WINDOWPOSCHANGED:
                // Updating our layered pixels can synchronously report a
                // position change even though the application did not move
                // or resize the window. Do not queue another capture for it.
                if(!self.presenting)self.Request();
                break;
            case WM_COMMAND:{
                const auto source=reinterpret_cast<HWND>(lp);
                const UINT code=HIWORD(wp);
                if(source&&self.IsEdit(source)&&(code==EN_CHANGE||code==EN_UPDATE))self.RequestEdit(source,true);
                else self.Request(true);
                break;
            }
            case WM_SETFOCUS:case WM_KILLFOCUS:case WM_ACTIVATE:
            case WM_SHOWWINDOW:case WM_ENABLE:
                self.Request(m==WM_SETFOCUS);break;
            default:break;
            }
        }
        return DefSubclassProc(w,m,wp,lp);
    }
};
int Px(float x,unsigned dpi) noexcept{return static_cast<int>(std::lround(x*static_cast<float>(dpi)/96.f));}
std::wstring Wide(const std::string &x) { return lume::text::Wide(x); }
std::string Utf8(const std::wstring &x) { return lume::text::Utf8(x); }
std::wstring Text(HWND w) {
    const int n=GetWindowTextLengthW(w);
    std::wstring text(static_cast<std::size_t>(n)+1,0);
    GetWindowTextW(w,text.data(),n+1);
    text.resize(static_cast<std::size_t>(n));
    return text;
}
bool Number(HWND w,int minimum,int maximum,int &out) {
    auto text=Text(w);
    if(text.empty()||text.size()>10)return false;
    long long value=0;
    for(auto c:text) {
        if(c<L'0'||c>L'9')return false;
        value=value*10+c-L'0';
        if(value>INT_MAX)return false;
    }
    if(value<minimum||value>maximum)return false;
    out=static_cast<int>(value);
    return true;
}
bool Composing(HWND w) {
    if(GetPropW(w,kComposing))return true;
    auto imc=ImmGetContext(w);
    const bool active=imc&&ImmGetCompositionStringW(imc,GCS_COMPSTR,nullptr,0)>0;
    if(imc)ImmReleaseContext(w,imc);
    return active;
}
void Move(HWND w,CalendarRect r,unsigned dpi){MoveWindow(w,Px(r.x,dpi),Px(r.y,dpi),Px(r.width,dpi),Px(r.height,dpi),TRUE);}
void Fence(const std::vector<HWND> &items,HWND current,bool backwards) {
    std::vector<HWND> enabled;
    for(auto w:items)if(IsWindowEnabled(w)&&IsWindowVisible(w))enabled.push_back(w);
    if(enabled.empty())return;
    auto it=std::find(enabled.begin(),enabled.end(),current);
    auto i=it==enabled.end()?0:static_cast<int>(it-enabled.begin());
    i=(i+(backwards?-1:1)+static_cast<int>(enabled.size()))%static_cast<int>(enabled.size());
    SetFocus(enabled[static_cast<std::size_t>(i)]);
}
Surface::Surface(unsigned d,const calendar::Preferences &p,bool light):
    dpi(d),foreground(light?SheetText:Rgb(p.TextColor().rgb)),accent(light?SheetAccent:Rgb(p.HighlightColor().rgb)),
    preferences_(p),light_(light){
    Gdiplus::GdiplusStartupInput input;Gdiplus::GdiplusStartup(&graphicsToken_,&input,nullptr);
    // The native EDIT keeps input semantics and font metrics. Its visible text
    // is painted by the DirectWrite adapter, including the glass matte passes.
    font=CreateFontW(-Px(13,d),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,ui_font::Family(L"日程"));
    background=CreateSolidBrush(light?SheetPaper:RGB(31,33,38));
    editBackground=CreateSolidBrush(light?SheetPaper:RGB(28,30,34));
}
Surface::~Surface(){material_.reset();if(font)DeleteObject(font);if(background)DeleteObject(background);if(editBackground)DeleteObject(editBackground);if(graphicsToken_)Gdiplus::GdiplusShutdown(graphicsToken_);}
void Surface::Attach(HWND window,bool popoverShadow){popoverShadow_=popoverShadow;material_=std::make_unique<MaterialLayer>(*this);material_->Attach(window);}
void Surface::AttachOpaque(HWND window,float radius,std::optional<POINT> origin,HWND pickerTrigger){
    opaque_=true;opaqueRadius_=std::max(0.f,radius);
    material_=std::make_unique<MaterialLayer>(*this);
    material_->sheetOrigin=origin;material_->trigger=pickerTrigger;material_->Attach(window);
}
void Surface::DismissPicker(){if(material_)material_->DismissPicker();}
void Surface::Show(HWND initialFocus){if(material_)material_->Show(initialFocus);}
void Surface::Refresh(){if(material_)material_->Request();}
void Surface::Clear(HDC dc,RECT rect) const {
    FillRect(dc,&rect,capturing_&&!opaque_?static_cast<HBRUSH>(GetStockObject(matte_?WHITE_BRUSH:BLACK_BRUSH)):background);
}
HWND Surface::Add(HWND parent,HWND target,const wchar_t *kind,const wchar_t *text,int id,DWORD style){
    HWND w=CreateWindowExW(0,kind,text,WS_CHILD|WS_VISIBLE|WS_TABSTOP|style,0,0,1,1,parent,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    if(w){SendMessageW(w,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        if((lstrcmpiW(kind,L"EDIT")==0 || (lstrcmpiW(kind,L"BUTTON")==0 && (style&BS_TYPEMASK)!=BS_OWNERDRAW))
            && !direct_write_edit::Attach(w)){DestroyWindow(w);return nullptr;}
        SetWindowSubclass(w,ControlProc,1,reinterpret_cast<DWORD_PTR>(target));}
    return w;
}
void Surface::Background(HDC dc,RECT r) const {
    if(light_){Clear(dc,r);Rounded(dc,r,16.f*dpi/96.f,CLR_INVALID,RGB(216,215,218));return;}
    if(capturing_){Clear(dc,r);Rounded(dc,r,16.f*dpi/96.f,CLR_INVALID,RGB(255,255,255),255,61);return;}
    RoundedWindowPaint buffer(dc,r.right,r.bottom);
    FillRect(buffer.Dc(),&r,background);
    Rounded(buffer.Dc(),r,16.f*dpi/96.f,CLR_INVALID,RGB(75,78,84));
    buffer.Present(8.f*dpi/96.f);
}
void Surface::Label(HDC dc,const std::wstring &text,CalendarRect r,unsigned align,int size) const{
    direct_write::Style style;
    style.size=static_cast<float>(Px(static_cast<float>(size),dpi));
    style.weight=size>=18?FW_SEMIBOLD:FW_NORMAL;
    style.flags=align|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX;
    RECT rect{Px(r.x,dpi),Px(r.y,dpi),Px(r.Right(),dpi),Px(r.Bottom(),dpi)};
    direct_write::Draw(dc,text,rect,foreground,style);
}
void Surface::EditFrame(HDC dc,CalendarRect r,bool focused) const {
    const RECT rect{Px(r.x,dpi),Px(r.y,dpi),Px(r.Right(),dpi),Px(r.Bottom(),dpi)};
    if(light_)Rounded(dc,rect,12.f*dpi/96.f,SheetPaper,focused?accent:RGB(222,223,228));
    else if(capturing_)Rounded(dc,rect,14.f*dpi/96.f,RGB(0,0,0),RGB(255,255,255),26,56);
    else Rounded(dc,rect,14.f*dpi/96.f,RGB(28,30,34),RGB(80,82,86));
}
void Surface::Separator(HDC dc,float y,float width) const {
    const float scale=static_cast<float>(dpi)/96.f;
    Gdiplus::Graphics graphics(dc);graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    // Original schedule-field border: one DIP, white14%; source-over on both
    // matte passes preserves its alpha in the reconstructed foreground.
    Gdiplus::SolidBrush brush(capturing_?Gdiplus::Color(36,255,255,255):Gdiplus::Color(255,63,64,68));
    graphics.FillRectangle(&brush,0.f,y*scale,width*scale,scale);
}
void Surface::Button(const DRAWITEMSTRUCT &item,bool selected,COLORREF swatch,Appearance appearance,
                     bool today,bool muted,int fontSize) const{
    auto dc=item.hDC;RECT r=item.rcItem;Clear(dc,r);const bool down=(item.itemState&ODS_SELECTED)!=0;
    if(light_) {
        const float scale=dpi/96.f;
        const bool choice=appearance==Appearance::Choice,filled=!choice&&(selected||appearance==Appearance::Filled);
        const bool focus=(item.itemState&ODS_FOCUS)!=0;
        const auto fill=filled?(down?RGB(34,97,214):accent):down?RGB(216,230,255):focus?RGB(231,239,255):SheetPaper;
        const auto border=!filled&&!choice&&(today||focus)?accent:CLR_INVALID;
        Rounded(dc,r,11.f*scale,fill,border);
        if(focus&&filled){
            RECT inner=r;InflateRect(&inner,-Px(2,dpi),-Px(2,dpi));
            Rounded(dc,inner,8.f*scale,CLR_INVALID,SheetPaper,255,170);
        }
        auto ink=filled?SheetPaper:today?accent:muted?RGB(146,146,151):foreground;
        if(item.itemState&ODS_DISABLED)ink=RGB(182,183,188);
        if(choice){
            if(selected){
                Gdiplus::Graphics graphics(dc);graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                Gdiplus::Pen pen(todo_ui::Color(accent),1.6f*scale);
                const float y=(r.bottom+r.top)*.5f;
                graphics.DrawLine(&pen,7.f*scale,y,10.f*scale,y+3.f*scale);
                graphics.DrawLine(&pen,10.f*scale,y+3.f*scale,16.f*scale,y-4.f*scale);
            }
            r.left+=Px(24,dpi);r.right-=Px(8,dpi);
        }
        direct_write::Style style;
        style.size=static_cast<float>(Px(static_cast<float>(fontSize),dpi));
        style.flags=(choice?DT_LEFT:DT_CENTER)|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX;
        direct_write::Draw(dc,Text(item.hwndItem),r,ink,style);
        return;
    }
    if(appearance==Appearance::Swatch) {
        Gdiplus::Graphics graphics(dc);graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        const float scale=static_cast<float>(dpi)/96.f,diameter=22*scale;
        const float x=r.left+(r.right-r.left-diameter)/2,y=r.top+(r.bottom-r.top-diameter)/2;
        Gdiplus::SolidBrush fill(todo_ui::Color(swatch==CLR_INVALID?RGB(31,33,38):swatch));
        Gdiplus::Pen pen(todo_ui::Color(RGB(132,133,136)),1.f);
        graphics.FillEllipse(&fill,x,y,diameter,diameter);graphics.DrawEllipse(&pen,x,y,diameter,diameter);
        if(swatch==CLR_INVALID) {
            graphics.DrawLine(&pen,x+4*scale,y+18*scale,x+18*scale,y+4*scale);
        }
        if(selected) {
            Gdiplus::Pen ring(todo_ui::Color(foreground),2*scale);
            graphics.DrawEllipse(&ring,x-3*scale,y-3*scale,28*scale,28*scale);
        }
    }
    else {
        if(selected||appearance==Appearance::Filled)
            Rounded(dc,r,5.f*dpi/96.f,accent);
        else if(down)
            // calendar-todos.css: white 15% interaction feedback, never an
            // opaque dark tile. Source-over also works on the fallback panel.
            Rounded(dc,r,5.f*dpi/96.f,RGB(255,255,255),CLR_INVALID,38);
        if(today) {
            Rounded(dc,r,5.f*dpi/96.f,CLR_INVALID,accent);
        }
        const auto text=Text(item.hwndItem);
        direct_write::Style style;
        style.size=static_cast<float>(Px(static_cast<float>(fontSize),dpi));
        style.flags=DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX;
        auto textColor=foreground;
        if(muted)textColor=RGB((GetRValue(foreground)*45+31*55)/100,
                              (GetGValue(foreground)*45+33*55)/100,(GetBValue(foreground)*45+38*55)/100);
        if(item.itemState&ODS_DISABLED)textColor=RGB(110,113,121);
        InflateRect(&r,-Px(2,dpi),0);
        if(appearance==Appearance::Schedule) {
            RECT arrow=r;arrow.left=arrow.right-Px(14,dpi);
            direct_write::Draw(dc,L"›",arrow,textColor,style);r.right-=Px(22,dpi);
        }
        if(appearance==Appearance::Schedule)style.flags=(style.flags&~DT_CENTER)|DT_RIGHT;
        direct_write::Draw(dc,text,r,textColor,style);
    }
    if(item.itemState&ODS_FOCUS){InflateRect(&r,-2,-2);DrawFocusRect(dc,&r);}
}
LRESULT Surface::Color(HDC dc,HWND control) const{
    SetTextColor(dc,foreground);
    if(!capturing_||opaque_){LOGBRUSH brush{};GetObjectW(editBackground,sizeof(brush),&brush);SetBkColor(dc,brush.lbColor);return reinterpret_cast<LRESULT>(editBackground);}
    const auto style=InputStyle(control);
    const auto channel=[&](BYTE fill,BYTE matte){return (fill*style.alpha+matte*(255-style.alpha)+127)/255;};
    const COLORREF color=RGB(channel(GetRValue(style.fill),GetRValue(matte_)),
                             channel(GetGValue(style.fill),GetGValue(matte_)),
                             channel(GetBValue(style.fill),GetBValue(matte_)));
    SetBkColor(dc,color);SetDCBrushColor(dc,color);
    return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
}
}
