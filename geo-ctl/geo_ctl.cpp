// GeoBoard: an ActiveX control that draws a small geometry construction inside a
// PowerPoint slide, so a point can be dragged during a presentation.
//
// Build (x64, matching a 64-bit Office):
//   cl /nologo /LD /EHsc /O2 geo_ctl.cpp /link /out:GeoBoard.dll ole32.lib oleaut32.lib uuid.lib user32.lib gdi32.lib advapi32.lib
// Register:  regsvr32 GeoBoard.dll     (or GeoBoard.dll /regserver)
//
// The control keeps four free points (A, B, C, D), a segment AB, a line through C
// and D, and a circle centred at A through B. E is the first intersection of the
// line and the circle and recomputes whenever a free point moves.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <olectl.h>
#include <ocidl.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <new>

#include <initguid.h>
// {A3F5B2C1-7D4E-4A9B-9C2D-6E1F0B3A5C7D}
DEFINE_GUID(CLSID_GeoBoard, 0xa3f5b2c1, 0x7d4e, 0x4a9b, 0x9c, 0x2d, 0x6e, 0x1f, 0x0b, 0x3a, 0x5c, 0x7d);

static const char *kProgID = "GeoBoard.Control";
// Type library and interface GUIDs from geo_ctl.idl.
static const char *kLibID = "{A3F5B2C2-7D4E-4A9B-9C2D-6E1F0B3A5C7D}";
static const char *kClassName = "GeoBoardControlWindow";
static HINSTANCE g_hinst;
static LONG g_locks;
static LONG g_objects;

// ---- the construction ----------------------------------------------------

struct Pt { double x, y; };

struct Board {
    Pt A{ -1.6, -0.9 }, B{ 1.2, 1.4 }, C{ 2.2, -1.6 }, D{ -0.4, 2.6 };
};

static double circle_radius(const Board &b) {
    double dx = b.B.x - b.A.x, dy = b.B.y - b.A.y;
    return sqrt(dx * dx + dy * dy);
}

// the first intersection of the line through C and D with the circle at A
static bool line_circle(const Board &b, Pt *out) {
    double r = circle_radius(b);
    double dx = b.D.x - b.C.x, dy = b.D.y - b.C.y;
    double fx = b.C.x - b.A.x, fy = b.C.y - b.A.y;
    double a = dx * dx + dy * dy;
    if (a < 1e-12) return false;
    double bq = 2 * (fx * dx + fy * dy);
    double c = fx * fx + fy * fy - r * r;
    double disc = bq * bq - 4 * a * c;
    if (disc < 0) return false;
    double t = (-bq - sqrt(disc)) / (2 * a);
    out->x = b.C.x + t * dx;
    out->y = b.C.y + t * dy;
    return true;
}

// ---- rendering -----------------------------------------------------------

struct View {
    double x0, y0, x1, y1;   // world box shown
    int w, h;
    float s;                 // pixels per unit

    float px(double x) const { return (float)((x - x0) * s + (w - (x1 - x0) * s) / 2); }
    float py(double y) const { return (float)((y1 - y) * s + (h - (y1 - y0) * s) / 2); }
};

static View make_view(int w, int h) {
    View v;
    v.w = w;
    v.h = h;
    v.x0 = -5.8; v.y0 = -5.0; v.x1 = 5.8; v.y1 = 3.6;
    double sx = w / (v.x1 - v.x0), sy = h / (v.y1 - v.y0);
    v.s = (float)(sx < sy ? sx : sy) * 0.92f;
    return v;
}

static void stroke_line(HDC dc, const View &v, double ax, double ay, double bx, double by) {
    MoveToEx(dc, (int)v.px(ax), (int)v.py(ay), NULL);
    LineTo(dc, (int)v.px(bx), (int)v.py(by));
}

// the part of an infinite line inside a box
static bool clip_line(double ax, double ay, double bx, double by,
                      double x0, double y0, double x1, double y1,
                      double *ox, double *oy, double *ex, double *ey) {
    double dx = bx - ax, dy = by - ay;
    double t0 = -1e18, t1 = 1e18;
    if (fabs(dx) < 1e-12) {
        if (ax < x0 || ax > x1) return false;
    } else {
        double a = (x0 - ax) / dx, b = (x1 - ax) / dx;
        if (a > b) { double t = a; a = b; b = t; }
        if (a > t0) t0 = a;
        if (b < t1) t1 = b;
    }
    if (fabs(dy) < 1e-12) {
        if (ay < y0 || ay > y1) return false;
    } else {
        double a = (y0 - ay) / dy, b = (y1 - ay) / dy;
        if (a > b) { double t = a; a = b; b = t; }
        if (a > t0) t0 = a;
        if (b < t1) t1 = b;
    }
    if (t0 > t1) return false;
    *ox = ax + t0 * dx; *oy = ay + t0 * dy;
    *ex = ax + t1 * dx; *ey = ay + t1 * dy;
    return true;
}

static void draw_board(const Board &b, HDC dc, int w, int h) {
    View v = make_view(w, h);
    RECT all = { 0, 0, w, h };
    FillRect(dc, &all, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);

    // axes
    HPEN axis = CreatePen(PS_SOLID, 1, RGB(210, 214, 220));
    HGDIOBJ old = SelectObject(dc, axis);
    stroke_line(dc, v, v.x0, 0, v.x1, 0);
    stroke_line(dc, v, 0, v.y0, 0, v.y1);
    SelectObject(dc, old);
    DeleteObject(axis);

    HPEN pen = CreatePen(PS_SOLID, 2, RGB(37, 99, 235));
    old = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    // circle, segment, line
    double r = circle_radius(b);
    Ellipse(dc, (int)v.px(b.A.x - r), (int)v.py(b.A.y + r), (int)v.px(b.A.x + r), (int)v.py(b.A.y - r));
    stroke_line(dc, v, b.A.x, b.A.y, b.B.x, b.B.y);
    double ax, ay, bx, by;
    if (clip_line(b.C.x, b.C.y, b.D.x, b.D.y, v.x0, v.y0, v.x1, v.y1, &ax, &ay, &bx, &by))
        stroke_line(dc, v, ax, ay, bx, by);

    SelectObject(dc, oldBrush);
    SelectObject(dc, old);
    DeleteObject(pen);

    HFONT font = CreateFontA(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, "Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetTextColor(dc, RGB(17, 24, 39));

    Pt pts[4] = { b.A, b.B, b.C, b.D };
    const char *names[4] = { "A", "B", "C", "D" };
    for (int i = 0; i < 4; i++) {
        HBRUSH br = CreateSolidBrush(RGB(37, 99, 235));
        HGDIOBJ ob = SelectObject(dc, br);
        HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
        int cx = (int)v.px(pts[i].x), cy = (int)v.py(pts[i].y);
        Ellipse(dc, cx - 5, cy - 5, cx + 5, cy + 5);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(br);
        TextOutA(dc, cx + 8, cy - 20, names[i], 1);
    }

    Pt e;
    if (line_circle(b, &e)) {
        HBRUSH br = CreateSolidBrush(RGB(14, 165, 233));
        HGDIOBJ ob = SelectObject(dc, br);
        HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
        int cx = (int)v.px(e.x), cy = (int)v.py(e.y);
        Ellipse(dc, cx - 5, cy - 5, cx + 5, cy + 5);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(br);
        TextOutA(dc, cx + 8, cy - 20, "E", 1);
    }

    SelectObject(dc, oldFont);
    DeleteObject(font);
}

// ---- the control ---------------------------------------------------------

static void note(const char *what);
static void note_iid(const char *what, REFIID riid);

class GeoCtl : public IOleObject,
               public IOleControl,
               public IOleInPlaceObject,
               public IOleInPlaceActiveObject,
               public IViewObject2,
               public IPersistStorage,
               public IDataObject,
               public IDispatch {
  public:
    GeoCtl(IUnknown *outer) : m_ref(1), m_outer(outer), m_site(NULL), m_inPlaceSite(NULL),
                             m_frame(NULL), m_hwnd(NULL), m_active(FALSE), m_uiActive(FALSE), m_dirty(FALSE) {
        SetRectEmpty(&m_rect);
        // Extents are HIMETRIC (0.01 mm), as GetExtent/SetExtent exchange them.
        m_extent.cx = 560 * 2540 / 96;
        m_extent.cy = 360 * 2540 / 96;
        InterlockedIncrement(&g_objects);
    }

    // IUnknown. Office creates controls aggregated (non-NULL outer, IID_IUnknown),
    // so the inner unknown is the controlling unknown and refs go to the outer.
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) {
        if (!ppv) return E_POINTER;
        *ppv = NULL;
        note_iid("QI", riid);
        if (IsEqualIID(riid, IID_IUnknown)) {
            *ppv = static_cast<IUnknown *>(static_cast<IOleObject *>(this));
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_IOleObject))
            *ppv = static_cast<IOleObject *>(this);
        else if (IsEqualIID(riid, IID_IOleControl))
            *ppv = static_cast<IOleControl *>(this);
        else if (IsEqualIID(riid, IID_IOleInPlaceObject) || IsEqualIID(riid, IID_IOleWindow))
            *ppv = static_cast<IOleInPlaceObject *>(this);
        else if (IsEqualIID(riid, IID_IOleInPlaceActiveObject))
            *ppv = static_cast<IOleInPlaceActiveObject *>(this);
        else if (IsEqualIID(riid, IID_IViewObject2) || IsEqualIID(riid, IID_IViewObject))
            *ppv = static_cast<IViewObject2 *>(this);
        else if (IsEqualIID(riid, IID_IPersistStorage) || IsEqualIID(riid, IID_IPersist))
            *ppv = static_cast<IPersistStorage *>(this);
        else if (IsEqualIID(riid, IID_IDataObject))
            *ppv = static_cast<IDataObject *>(this);
        else if (IsEqualIID(riid, IID_IDispatch))
            *ppv = static_cast<IDispatch *>(this);
        if (*ppv) {
            AddRef();
            return S_OK;
        }
        // Not delegating to the outer: an outer that forwards back to us would
        // bounce forever (stack overflow seen in OLEAUT32).
        note_iid("QI-E_NOINTERFACE", riid);
        return E_NOINTERFACE;
    }
    // Aggregated: the inner's AddRef/Release belong to the outer unknown, which
    // owns our lifetime. Tracking them on our own count freed the inner right
    // after the factory returned (while the outer still pointed at it) and
    // crashed PowerPoint.
    STDMETHODIMP_(ULONG) AddRef() {
        if (m_outer) { note("AddRef->outer"); return m_outer->AddRef(); }
        return (ULONG)InterlockedIncrement(&m_ref);
    }
    STDMETHODIMP_(ULONG) Release() {
        if (m_outer) { note("Release->outer"); ULONG r = m_outer->Release(); note("Release->outer done"); return r; }
        LONG n = InterlockedDecrement(&m_ref);
        if (n == 0) delete this;
        return n > 0 ? (ULONG)n : 0;
    }

    // IOleObject
    STDMETHODIMP SetClientSite(IOleClientSite *site) {
        note("SetClientSite");
        if (m_site) m_site->Release();
        m_site = site;
        if (m_site) m_site->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetClientSite(IOleClientSite **site) {
        note("GetClientSite");
        if (!site) return E_POINTER;
        *site = m_site;
        if (m_site) m_site->AddRef();
        return S_OK;
    }
    STDMETHODIMP SetHostNames(LPCOLESTR, LPCOLESTR) { return S_OK; }
    STDMETHODIMP Close(DWORD) {
        InPlaceDeactivate();
        if (m_site) { m_site->Release(); m_site = NULL; }
        return S_OK;
    }
    STDMETHODIMP SetMoniker(DWORD, IMoniker *) { return E_NOTIMPL; }
    STDMETHODIMP GetMoniker(DWORD, DWORD, IMoniker **) { return E_NOTIMPL; }
    STDMETHODIMP InitFromData(IDataObject *, BOOL, DWORD) { return E_NOTIMPL; }
    STDMETHODIMP GetClipboardData(DWORD, IDataObject **) { return E_NOTIMPL; }
    STDMETHODIMP DoVerb(LONG verb, LPMSG msg, IOleClientSite *site, LONG, HWND, LPCRECT) {
        char buf[64];
        sprintf(buf, "DoVerb %ld", (long)verb);
        note(buf);
        if (site) SetClientSite(site);
        switch (verb) {
        case OLEIVERB_SHOW:
        case OLEIVERB_INPLACEACTIVATE:
        case OLEIVERB_UIACTIVATE:
        case OLEIVERB_PRIMARY:
            return ActivateInPlace();
        case OLEIVERB_HIDE:
            InPlaceDeactivate();
            return S_OK;
        }
        return S_OK;
    }
    STDMETHODIMP EnumVerbs(IEnumOLEVERB **) { return E_NOTIMPL; }
    STDMETHODIMP Update() { note("Update"); Invalidate(); return S_OK; }
    STDMETHODIMP IsUpToDate() { return S_OK; }
    STDMETHODIMP GetUserClassID(CLSID *clsid) { if (!clsid) return E_POINTER; *clsid = CLSID_GeoBoard; return S_OK; }
    STDMETHODIMP GetUserType(DWORD, LPOLESTR *type) {
        if (!type) return E_POINTER;
        const wchar_t *name = L"GeoBoard";
        size_t n = (wcslen(name) + 1) * sizeof(wchar_t);
        *type = (LPOLESTR)CoTaskMemAlloc(n);
        if (!*type) return E_OUTOFMEMORY;
        memcpy(*type, name, n);
        return S_OK;
    }
    STDMETHODIMP SetExtent(DWORD aspect, SIZEL *size) {
        if (size) {
            char buf[80];
            sprintf(buf, "SetExtent cx=%ld cy=%ld", (long)size->cx, (long)size->cy);
            note(buf);
        }
        if (!size) return E_POINTER;
        m_extent = *size;
        if (m_hwnd) {
            int w = 0, h = 0;
            pixel_size(&w, &h);
            SetWindowPos(m_hwnd, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER);
        }
        Invalidate();
        return S_OK;
    }
    STDMETHODIMP GetExtent(DWORD, SIZEL *size) {
        note("GetExtent");
        if (!size) return E_POINTER;
        *size = m_extent;
        return S_OK;
    }
    STDMETHODIMP Advise(IAdviseSink *, DWORD *) { return E_NOTIMPL; }
    STDMETHODIMP Unadvise(DWORD) { return E_NOTIMPL; }
    STDMETHODIMP EnumAdvise(IEnumSTATDATA **) { return E_NOTIMPL; }
    STDMETHODIMP GetMiscStatus(DWORD aspect, DWORD *status) {
        note("GetMiscStatus");
        if (!status) return E_POINTER;
        *status = aspect == DVASPECT_CONTENT ? (OLEMISC_INSIDEOUT | OLEMISC_ACTIVATEWHENVISIBLE |
                                                OLEMISC_SETCLIENTSITEFIRST | OLEMISC_RECOMPOSEONRESIZE)
                                             : 0;
        return S_OK;
    }
    STDMETHODIMP SetColorScheme(LOGPALETTE *) { return E_NOTIMPL; }

    // IOleControl: no mnemonics, no ambient-property behaviour yet.
    STDMETHODIMP GetControlInfo(CONTROLINFO *info) {
        if (!info) return E_POINTER;
        info->cb = sizeof(CONTROLINFO);
        info->hAccel = NULL;
        info->cAccel = 0;
        info->dwFlags = 0;
        return S_OK;
    }
    STDMETHODIMP OnMnemonic(MSG *) { return S_OK; }
    STDMETHODIMP OnAmbientPropertyChange(DISPID) { return S_OK; }
    STDMETHODIMP FreezeEvents(BOOL) { return S_OK; }

    // IDispatch: nothing scriptable yet
    STDMETHODIMP GetTypeInfoCount(UINT *count) { if (!count) return E_POINTER; *count = 0; return S_OK; }
    STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo **info) { if (info) *info = NULL; return E_NOTIMPL; }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR *, UINT, LCID, DISPID *) { return E_NOTIMPL; }
    STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS *, VARIANT *, EXCEPINFO *, UINT *) { return E_NOTIMPL; }

    // IOleWindow (through both in-place interfaces)
    STDMETHODIMP GetWindow(HWND *wnd) {
        note("GetWindow");
        if (!wnd) return E_POINTER;
        *wnd = m_hwnd;
        return m_hwnd ? S_OK : E_FAIL;
    }
    STDMETHODIMP ContextSensitiveHelp(BOOL) { return E_NOTIMPL; }

    // IOleInPlaceObject
    STDMETHODIMP InPlaceDeactivate() {
        if (!m_hwnd) return S_OK;
        if (m_frame) { m_frame->Release(); m_frame = NULL; }
        if (m_uiActive) UIDeactivate();
        DestroyWindow(m_hwnd);
        m_hwnd = NULL;
        m_active = FALSE;
        if (m_inPlaceSite) { m_inPlaceSite->Release(); m_inPlaceSite = NULL; }
        return S_OK;
    }
    STDMETHODIMP UIDeactivate() {
        if (m_uiActive) {
            m_uiActive = FALSE;
            if (m_frame) m_frame->SetActiveObject(NULL, NULL);
        }
        return S_OK;
    }
    STDMETHODIMP SetObjectRects(LPCRECT pos, LPCRECT clip) {
        note("SetObjectRects");
        if (!pos) return E_POINTER;
        m_rect = *pos;
        if (m_hwnd) SetWindowPos(m_hwnd, NULL, pos->left, pos->top, pos->right - pos->left,
                                 pos->bottom - pos->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Invalidate();
        return S_OK;
    }
    STDMETHODIMP ReactivateAndUndo() { return E_NOTIMPL; }

    // IOleInPlaceActiveObject
    STDMETHODIMP TranslateAccelerator(LPMSG) { return S_FALSE; }
    STDMETHODIMP OnFrameWindowActivate(BOOL) { return S_OK; }
    STDMETHODIMP OnDocWindowActivate(BOOL) { return S_OK; }
    STDMETHODIMP ResizeBorder(LPCRECT, IOleInPlaceUIWindow *, BOOL) { return S_OK; }
    STDMETHODIMP EnableModeless(BOOL) { return S_OK; }

    // IViewObject2
    STDMETHODIMP Draw(DWORD aspect, LONG, void *, DVTARGETDEVICE *, HDC, HDC hdc, LPCRECTL bounds,
                      LPCRECTL, BOOL(STDMETHODCALLTYPE *)(ULONG_PTR), ULONG_PTR) {
        note("Draw");
        if (aspect != DVASPECT_CONTENT || !bounds) return DV_E_DVASPECT;
        RECT rc = { (LONG)bounds->left, (LONG)bounds->top, (LONG)bounds->right, (LONG)bounds->bottom };
        RenderToDC(hdc, &rc);
        return S_OK;
    }
    STDMETHODIMP GetColorSet(DWORD, LONG, void *, DVTARGETDEVICE *, HDC, LOGPALETTE **palette) {
        if (palette) *palette = NULL;
        return S_FALSE;
    }
    STDMETHODIMP Freeze(DWORD, LONG, void *, DWORD *) { return E_NOTIMPL; }
    STDMETHODIMP Unfreeze(DWORD) { return E_NOTIMPL; }
    STDMETHODIMP SetAdvise(DWORD, DWORD, IAdviseSink *sink) {
        note("SetAdvise");
        if (m_advise) { m_advise->Release(); m_advise = NULL; }
        if (sink) { m_advise = sink; m_advise->AddRef(); }
        return S_OK;
    }

    // Tell the client the cached picture (its EMF) is stale.
    void notify_view_change() {
        if (m_advise) m_advise->OnViewChange(DVASPECT_CONTENT, -1);
        if (m_site) m_site->SaveObject();
    }
    STDMETHODIMP GetAdvise(DWORD *, DWORD *, IAdviseSink **sink) { if (sink) *sink = NULL; return S_OK; }
    STDMETHODIMP GetExtent(DWORD, LONG, DVTARGETDEVICE *, LPSIZEL size) {
        note("GetExtent2");
        if (!size) return E_POINTER;
        *size = m_extent;
        return S_OK;
    }

    // IPersistStorage
    STDMETHODIMP GetClassID(CLSID *clsid) { note("GetClassID"); if (!clsid) return E_POINTER; *clsid = CLSID_GeoBoard; return S_OK; }
    STDMETHODIMP IsDirty() { note("IsDirty"); return m_dirty ? S_OK : S_FALSE; }
    STDMETHODIMP InitNew(IStorage *) { note("InitNew"); m_dirty = TRUE; return S_OK; }
    STDMETHODIMP Load(IStorage *storage) {
        note("Load");
        if (!storage) return E_POINTER;
        IStream *st = NULL;
        if (FAILED(storage->OpenStream(L"GeoBoard", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &st)) || !st)
            return S_OK;
        Pt pts[4];
        ULONG read = 0;
        if (SUCCEEDED(st->Read(pts, sizeof pts, &read)) && read == sizeof pts) {
            m_board.A = pts[0]; m_board.B = pts[1]; m_board.C = pts[2]; m_board.D = pts[3];
        }
        st->Release();
        m_dirty = FALSE;
        Invalidate();
        return S_OK;
    }
    STDMETHODIMP Save(IStorage *storage, BOOL) {
        note("Save");
        if (!storage) return E_POINTER;
        IStream *st = NULL;
        if (FAILED(storage->CreateStream(L"GeoBoard", STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &st)) || !st)
            return E_FAIL;
        Pt pts[4] = { m_board.A, m_board.B, m_board.C, m_board.D };
        st->Write(pts, sizeof pts, NULL);
        st->Commit(STGC_DEFAULT);
        st->Release();
        m_dirty = FALSE;
        return S_OK;
    }
    STDMETHODIMP SaveCompleted(IStorage *) { return S_OK; }
    STDMETHODIMP HandsOffStorage() { return S_OK; }

    // IDataObject: PowerPoint renders the control on a slide from the
    // presentation data (EMF / metafile picture) it asks for here; refusing
    // showed the red-X placeholder.
    static HENHMETAFILE render_emf(const Board &b, int w, int h) {
        HDC ref = GetDC(NULL);
        // rclFrame is in 0.01 mm units; the pixels are at 96 dpi.
        RECT rc = { 0, 0, w * 2540 / 96, h * 2540 / 96 };
        HDC dc = CreateEnhMetaFileA(ref, NULL, &rc, "GeoBoard\0\0");
        if (!dc) { ReleaseDC(NULL, ref); return NULL; }
        draw_board(b, dc, w, h);
        HENHMETAFILE emf = CloseEnhMetaFile(dc);
        ReleaseDC(NULL, ref);
        return emf;
    }
    void pixel_size(int *w, int *h) const {
        int pw = (int)(m_extent.cx * 96 / 2540);
        int ph = (int)(m_extent.cy * 96 / 2540);
        if (pw < 64) pw = 560;
        if (ph < 64) ph = 360;
        *w = pw;
        *h = ph;
    }
    STDMETHODIMP GetData(FORMATETC *fmt, STGMEDIUM *stg) {
        if (!fmt || !stg) return E_POINTER;
        {
            char buf[96];
            sprintf(buf, "GetData cf=%u tymed=0x%lX aspect=%lu", (unsigned)fmt->cfFormat,
                    (unsigned long)fmt->tymed, (unsigned long)fmt->dwAspect);
            note(buf);
        }
        if (fmt->dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;
        int w, h;
        pixel_size(&w, &h);
        if (fmt->cfFormat == CF_ENHMETAFILE && (fmt->tymed & TYMED_ENHMF)) {
            HENHMETAFILE emf = render_emf(m_board, w, h);
            if (!emf) return E_FAIL;
            stg->tymed = TYMED_ENHMF;
            stg->hEnhMetaFile = emf;
            stg->pUnkForRelease = NULL;
            return S_OK;
        }
        if (fmt->cfFormat == CF_METAFILEPICT && (fmt->tymed & TYMED_MFPICT)) {
            HENHMETAFILE emf = render_emf(m_board, w, h);
            if (!emf) return E_FAIL;
            HDC ref = GetDC(NULL);
            HMETAFILE hmf = NULL;
            UINT bytes = GetWinMetaFileBits(emf, 0, NULL, MM_ANISOTROPIC, ref);
            if (bytes) {
                BYTE *buf = (BYTE *)GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
                if (buf) {
                    // The WMF bits go straight into an HMETAFILE for METAFILEPICT.
                    GetWinMetaFileBits(emf, bytes, buf, MM_ANISOTROPIC, ref);
                    hmf = SetMetaFileBitsEx(bytes, buf);
                    GlobalFree(buf);
                }
            }
            ReleaseDC(NULL, ref);
            DeleteEnhMetaFile(emf);
            if (!hmf) return E_FAIL;
            HGLOBAL glob = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(METAFILEPICT));
            if (!glob) { DeleteMetaFile(hmf); return E_OUTOFMEMORY; }
            METAFILEPICT *mfp = (METAFILEPICT *)GlobalLock(glob);
            mfp->mm = MM_ANISOTROPIC;
            mfp->xExt = m_extent.cx;
            mfp->yExt = m_extent.cy;
            mfp->hMF = hmf;
            GlobalUnlock(glob);
            stg->tymed = TYMED_MFPICT;
            stg->hGlobal = glob;
            stg->pUnkForRelease = NULL;
            return S_OK;
        }
        return DV_E_FORMATETC;
    }
    STDMETHODIMP GetDataHere(FORMATETC *, STGMEDIUM *) { return E_NOTIMPL; }
    STDMETHODIMP QueryGetData(FORMATETC *fmt) {
        if (!fmt) return E_POINTER;
        {
            char buf[96];
            sprintf(buf, "QueryGetData cf=%u tymed=0x%lX aspect=%lu", (unsigned)fmt->cfFormat,
                    (unsigned long)fmt->tymed, (unsigned long)fmt->dwAspect);
            note(buf);
        }
        if (fmt->dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;
        if ((fmt->cfFormat == CF_ENHMETAFILE && (fmt->tymed & TYMED_ENHMF)) ||
            (fmt->cfFormat == CF_METAFILEPICT && (fmt->tymed & TYMED_MFPICT)))
            return S_OK;
        return DV_E_FORMATETC;
    }
    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC *, FORMATETC *out) { if (out) out->ptd = NULL; return E_NOTIMPL; }
    STDMETHODIMP SetData(FORMATETC *, STGMEDIUM *, BOOL) { return E_NOTIMPL; }
    STDMETHODIMP EnumFormatEtc(DWORD, IEnumFORMATETC **out) { note("EnumFormatEtc"); if (out) *out = NULL; return E_NOTIMPL; }
    STDMETHODIMP DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) { return E_NOTIMPL; }
    STDMETHODIMP DUnadvise(DWORD) { return E_NOTIMPL; }
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA **out) { if (out) *out = NULL; return E_NOTIMPL; }

  public:
    ~GeoCtl() { InterlockedDecrement(&g_objects); if (m_advise) m_advise->Release(); }

    HRESULT ActivateInPlace() {
        note("ActivateInPlace");
        if (!m_site) { note("  no site"); return E_FAIL; }
        if (m_hwnd) return S_OK;
        if (!m_inPlaceSite && FAILED(m_site->QueryInterface(IID_IOleInPlaceSite, (void **)&m_inPlaceSite))) {
            note("  site has no IOleInPlaceSite");
            return E_FAIL;
        }
        HWND parent = NULL;
        m_inPlaceSite->GetWindow(&parent);
        note("  got parent window");

        // GetWindowContext's clip rect and frame info are required out params;
        // passing NULL there crashed PowerPoint on the second activation.
        int start_w = 0, start_h = 0;
        pixel_size(&start_w, &start_h);
        RECT pos = { 0, 0, start_w, start_h };
        RECT clip = pos;
        OLEINPLACEFRAMEINFO fi;
        memset(&fi, 0, sizeof fi);
        fi.cb = sizeof fi;
        IOleInPlaceUIWindow *doc = NULL;
        HRESULT hr = m_inPlaceSite->GetWindowContext(&m_frame, &doc, &pos, &clip, &fi);
        if (doc) doc->Release();
        if (FAILED(hr)) {
            note("  GetWindowContext failed");
            return hr;
        }
        m_inPlaceSite->OnInPlaceActivate();
        m_hwnd = CreateWindowExA(0, kClassName, "", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                 pos.left, pos.top, pos.right - pos.left, pos.bottom - pos.top,
                                 parent, NULL, g_hinst, this);
        note(m_hwnd ? "  window created" : "  CreateWindow failed");
        if (!m_hwnd) return E_FAIL;
        m_active = TRUE;
        m_rect = pos;
        if (m_frame) {
            m_frame->SetActiveObject(static_cast<IOleInPlaceActiveObject *>(this), L"GeoBoard");
            m_uiActive = TRUE;
        }
        ShowWindow(m_hwnd, SW_SHOW);
        Invalidate();
        return S_OK;
    }

    void Invalidate() {
        if (m_hwnd) InvalidateRect(m_hwnd, NULL, FALSE);
    }

    void client_size(int *w, int *h) const {
        RECT rc;
        if (!m_hwnd || !GetClientRect(m_hwnd, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) {
            *w = 560;
            *h = 360;
            return;
        }
        *w = rc.right - rc.left;
        *h = rc.bottom - rc.top;
    }

    void RenderToDC(HDC target, const RECT *rc) {
        int w = rc->right - rc->left, h = rc->bottom - rc->top;
        if (w <= 0 || h <= 0) return;
        HDC mem = CreateCompatibleDC(target);
        HBITMAP bmp = CreateCompatibleBitmap(target, w, h);
        HGDIOBJ old = SelectObject(mem, bmp);
        draw_board(m_board, mem, w, h);
        BitBlt(target, rc->left, rc->top, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);

    LONG m_ref;
    IUnknown *m_outer;
    IOleClientSite *m_site;
    IOleInPlaceSite *m_inPlaceSite;
    IOleInPlaceFrame *m_frame;
    HWND m_hwnd;
    BOOL m_active, m_uiActive, m_dirty;
    RECT m_rect;
    SIZEL m_extent;
    Board m_board;
    int m_drag = -1;
    IAdviseSink *m_advise = NULL;
};

static Pt *free_points(Board &b, Pt *pts) {
    pts[0] = b.A; pts[1] = b.B; pts[2] = b.C; pts[3] = b.D;
    return pts;
}

LRESULT CALLBACK GeoCtl::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GeoCtl *self = (GeoCtl *)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    if (msg == WM_CREATE) {
        CREATESTRUCTA *cs = (CREATESTRUCTA *)lp;
        self = (GeoCtl *)cs->lpCreateParams;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)self);
    }
    if (!self) return DefWindowProcA(hwnd, msg, wp, lp);
    return self->Handle(msg, wp, lp);
}

LRESULT GeoCtl::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(m_hwnd, &ps);
        RECT rc;
        GetClientRect(m_hwnd, &rc);
        RenderToDC(dc, &rc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE: {
        InvalidateRect(m_hwnd, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int cw = 560, ch = 360;
        client_size(&cw, &ch);
        View v = make_view(cw, ch);
        int x = (int)(short)LOWORD(lp), y = (int)(short)HIWORD(lp);
        Pt pts[4];
        free_points(m_board, pts);
        m_drag = -1;
        for (int i = 0; i < 4; i++) {
            float dx = (float)x - v.px(pts[i].x), dy = (float)y - v.py(pts[i].y);
            if (dx * dx + dy * dy < 12 * 12) { m_drag = i; break; }
        }
        if (m_drag >= 0) {
            char buf[64];
            sprintf(buf, "drag start idx=%d at %d,%d", m_drag, x, y);
            note(buf);
            SetCapture(m_hwnd);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (m_drag < 0) return 0;
        int cw = 560, ch = 360;
        client_size(&cw, &ch);
        View v = make_view(cw, ch);
        int x = (int)(short)LOWORD(lp), y = (int)(short)HIWORD(lp);
        Pt p;
        p.x = v.x0 + (x - (cw - (v.x1 - v.x0) * v.s) / 2) / v.s;
        p.y = v.y1 - (y - (ch - (v.y1 - v.y0) * v.s) / 2) / v.s;
        switch (m_drag) {
        case 0: m_board.A = p; break;
        case 1: m_board.B = p; break;
        case 2: m_board.C = p; break;
        case 3: m_board.D = p; break;
        }
        m_dirty = TRUE;
        InvalidateRect(m_hwnd, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP:
        if (m_drag >= 0) {
            {
                char buf[160];
                sprintf(buf, "drag end A=(%.2f,%.2f) B=(%.2f,%.2f) C=(%.2f,%.2f) D=(%.2f,%.2f)",
                        m_board.A.x, m_board.A.y, m_board.B.x, m_board.B.y,
                        m_board.C.x, m_board.C.y, m_board.D.x, m_board.D.y);
                note(buf);
            }
            m_drag = -1;
            ReleaseCapture();
            notify_view_change();
        }
        return 0;
    case WM_SETCURSOR: {
        int cw = 560, ch = 360;
        client_size(&cw, &ch);
        View v = make_view(cw, ch);
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(m_hwnd, &p);
        Pt pts[4];
        free_points(m_board, pts);
        bool over = false;
        for (int i = 0; i < 4; i++) {
            float dx = (float)p.x - v.px(pts[i].x), dy = (float)p.y - v.py(pts[i].y);
            if (dx * dx + dy * dy < 12 * 12) over = true;
        }
        SetCursor(LoadCursor(NULL, over ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    }
    return DefWindowProcA(m_hwnd, msg, wp, lp);
}

// ---- class factory and exports -------------------------------------------

class Factory : public IClassFactory {
  public:
    Factory() : m_ref(1) {}
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) {
        if (!ppv) return E_POINTER;
        *ppv = NULL;
        note_iid("factory QI", riid);
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
            *ppv = static_cast<IClassFactory *>(this);
        if (*ppv) { AddRef(); return S_OK; }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return (ULONG)InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        LONG n = InterlockedDecrement(&m_ref);
        if (n == 0) delete this;
        return n > 0 ? (ULONG)n : 0;
    }
  private:
    LONG m_ref;
  public:
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID riid, void **ppv) {
        note("CreateInstance entry");
        {
            char buf[96];
            sprintf(buf, "  outer=%p", (void *)outer);
            note(buf);
            note_iid("  CreateInstance riid", riid);
        }
        if (outer) note("  outer present: aggregating");
        GeoCtl *ctl = new GeoCtl(outer);
        note(ctl ? "  new GeoCtl ok" : "  new GeoCtl null");
        if (!ctl) return E_OUTOFMEMORY;
        HRESULT hr = ctl->QueryInterface(riid, ppv);
        char buf[64];
        sprintf(buf, "CreateInstance -> 0x%08lX", (unsigned long)hr);
        note(buf);
        ctl->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) { note("LockServer"); if (lock) InterlockedIncrement(&g_locks); else InterlockedDecrement(&g_locks); return S_OK; }
};

static void register_window_class() {
    static bool done = false;
    if (done) return;
    WNDCLASSEXA wc = { sizeof wc };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = GeoCtl::WndProc;
    wc.hInstance = g_hinst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = kClassName;
    RegisterClassExA(&wc);
    done = true;
}

// Tracing is off in normal builds; define GEOCTL_TRACE to write the call log
// to load.log (used to diagnose Office's activation sequence).
#ifdef GEOCTL_TRACE
static void note(const char *what) {
    FILE *f = fopen("C:\\Users\\huangyicao\\Downloads\\CUI\\geo-ctl\\load.log", "a");
    if (!f) return;
    fprintf(f, "%lu %s\n", GetCurrentProcessId(), what);
    fclose(f);
}

static void note_iid(const char *what, REFIID riid) {
    char buf[160];
    sprintf(buf, "%s {%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", what,
            (unsigned long)riid.Data1, riid.Data2, riid.Data3,
            riid.Data4[0], riid.Data4[1], riid.Data4[2], riid.Data4[3],
            riid.Data4[4], riid.Data4[5], riid.Data4[6], riid.Data4[7]);
    note(buf);
}
#else
static void note(const char *) {}
static void note_iid(const char *, REFIID) {}
#endif

BOOL APIENTRY DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hinst = inst;
        DisableThreadLibraryCalls(inst);
        register_window_class();
        note("loaded");
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **ppv) {
    note("DllGetClassObject");
    note_iid("DllGetClassObject riid", riid);
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!IsEqualCLSID(clsid, CLSID_GeoBoard)) return CLASS_E_CLASSNOTAVAILABLE;
    Factory *f = new Factory();
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release();                 // drop our own reference; *ppv holds one if it succeeded
    return hr;
}

STDAPI DllCanUnloadNow() { return (g_locks == 0 && g_objects == 0) ? S_OK : S_FALSE; }

static LONG set_key(HKEY root, const char *path, const char *value, const char *data) {
    HKEY key;
    LONG rc = RegCreateKeyExA(root, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL);
    if (rc != ERROR_SUCCESS) return rc;
    rc = RegSetValueExA(key, value, 0, REG_SZ, (const BYTE *)data, (DWORD)strlen(data) + 1);
    RegCloseKey(key);
    return rc;
}

STDAPI DllRegisterServer() {
    char dll[MAX_PATH];
    GetModuleFileNameA(g_hinst, dll, MAX_PATH);
    char clsid[64];
    sprintf(clsid, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
            (unsigned long)CLSID_GeoBoard.Data1, CLSID_GeoBoard.Data2, CLSID_GeoBoard.Data3,
            CLSID_GeoBoard.Data4[0], CLSID_GeoBoard.Data4[1], CLSID_GeoBoard.Data4[2],
            CLSID_GeoBoard.Data4[3], CLSID_GeoBoard.Data4[4], CLSID_GeoBoard.Data4[5],
            CLSID_GeoBoard.Data4[6], CLSID_GeoBoard.Data4[7]);
    char path[512];
    sprintf(path, "Software\\Classes\\CLSID\\%s", clsid);
    set_key(HKEY_CURRENT_USER, path, NULL, "GeoBoard");
    char sub[600];
    sprintf(sub, "%s\\InprocServer32", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, dll);
    set_key(HKEY_CURRENT_USER, sub, "ThreadingModel", "Apartment");
    sprintf(sub, "%s\\Control", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, "");
    sprintf(sub, "%s\\Insertable", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, "");
    sprintf(sub, "%s\\MiscStatus", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, "131473");
    sprintf(sub, "%s\\ProgID", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, kProgID);
    sprintf(sub, "%s\\Version", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, "1.0");
    sprintf(sub, "%s\\TypeLib", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, kLibID);
    sprintf(path, "Software\\Classes\\%s", kProgID);
    set_key(HKEY_CURRENT_USER, path, NULL, "GeoBoard");
    sprintf(sub, "%s\\CLSID", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, clsid);
    // Register the type library so LoadTypeLib / the Object Browser can find it.
    sprintf(path, "Software\\Classes\\TypeLib\\%s\\1.0", kLibID);
    set_key(HKEY_CURRENT_USER, path, NULL, "GeoBoard Type Library");
    sprintf(sub, "%s\\0\\win64", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, dll);
    sprintf(sub, "%s\\0\\win32", path);
    set_key(HKEY_CURRENT_USER, sub, NULL, dll);
    return S_OK;
}

STDAPI DllUnregisterServer() {
    char clsid[64];
    sprintf(clsid, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
            (unsigned long)CLSID_GeoBoard.Data1, CLSID_GeoBoard.Data2, CLSID_GeoBoard.Data3,
            CLSID_GeoBoard.Data4[0], CLSID_GeoBoard.Data4[1], CLSID_GeoBoard.Data4[2],
            CLSID_GeoBoard.Data4[3], CLSID_GeoBoard.Data4[4], CLSID_GeoBoard.Data4[5],
            CLSID_GeoBoard.Data4[6], CLSID_GeoBoard.Data4[7]);
    char path[512];
    sprintf(path, "Software\\Classes\\CLSID\\%s", clsid);
    RegDeleteTreeA(HKEY_CURRENT_USER, path);
    sprintf(path, "Software\\Classes\\%s", kProgID);
    RegDeleteTreeA(HKEY_CURRENT_USER, path);
    sprintf(path, "Software\\Classes\\TypeLib\\%s", kLibID);
    RegDeleteTreeA(HKEY_CURRENT_USER, path);
    return S_OK;
}
