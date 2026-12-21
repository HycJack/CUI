# GeoBoard: the geometry board inside PowerPoint

`GeoBoard.dll` is a small ActiveX control for Windows that draws a geometry
construction on a slide. It is the PowerPoint counterpart of
[`examples/geo.c`](../examples/geo.c), the CUI geometry board prototype: four
free points A, B, C and D, the segment AB, the line through C and D, the circle
centred at A through B, and E, the first intersection of that line and circle.

## What works

- Insert the control into a slide (see below).
- In a slide show (F5), drag A, B, C or D with the mouse; the circle, the line
  and E follow.
- The four points are stored in the presentation (`IPersistStorage`), so a
  saved deck reopens with the dragged construction.
- PowerPoint shows the control as a still picture (an EMF it asks for through
  `IDataObject::GetData`) outside a slide show; the picture is refreshed when a
  drag ends.

## Only in a slide show

PowerPoint hands mouse input to an ActiveX control only while the slide show is
running. In Normal view the click selects or moves the whole control shape and
the control's child window is not created. Start the show with F5 and drag
there. This is PowerPoint's behaviour, not a limitation of the control.

## Build

Needs the x64 MSVC build tools (`cl`, `midl`, `rc`), matching the bitness of
Office: 64-bit Office needs an x64 DLL. Run `build.cmd`; it calls `vcvars64.bat`
itself when `cl` is not on the PATH.

Debug tracing is off in a normal build. Compile with `/DGEOCTL_TRACE` to have
the control append every COM call it sees to `load.log`.

## Register

Run `register.cmd`, or `regsvr32 GeoBoard.dll`. Registration is per user:
`DllRegisterServer` writes under `HKCU\Software\Classes`, which Office reads,
so no administrator rights are needed. It registers:

- `CLSID\{A3F5B2C1-7D4E-4A9B-9C2D-6E1F0B3A5C7D}` with `InprocServer32`
  (`ThreadingModel` `Apartment`), `Control`, `Insertable`, `MiscStatus`
  (`131473`), `ProgID`, `Version`, `TypeLib`;
- the ProgID `GeoBoard.Control`;
- the type library `{A3F5B2C2-7D4E-4A9B-9C2D-6E1F0B3A5C7D}`, version 1.0.

Unregister with `regsvr32 /u GeoBoard.dll`.

## Insert into a slide

Through automation:

```powershell
$app = New-Object -ComObject PowerPoint.Application
$pres = $app.Presentations.Add($false)
$slide = $pres.Slides.Add(1, 12)
$shape = $slide.Shapes.AddOLEObject(60, 60, 400, 300, "GeoBoard.Control")
$pres.SaveAs("C:\path\board.pptx")
$app.Quit()
```

In PowerPoint's UI the control is listed as a registered control, but the
Developer tab's "More Controls" dialog was not tried here; the automation call
above is the tested path.

## Files

| File | What it is |
|---|---|
| `geo_ctl.cpp` | The control: COM interfaces, GDI drawing, drag handling, registration |
| `geo_ctl.idl` | Type library: an empty `IGeoBoard` dispinterface and the `GeoBoard` coclass |
| `geo_ctl.rc`, `geo_ctl.def` | Typelib and version resources; the COM exports |
| `build.cmd`, `register.cmd` | Build and register for the current user |
| `GeoBoard.dll`, `GeoBoard.tlb` | Build outputs (not tracked) |

## What Office asked for

This is the sequence that made insertion and activation work; useful when
changing the control:

- Office creates the control aggregated: its own `LoadLibrary`, then
  `DllGetClassObject`, `IClassFactory::CreateInstance` with a non-NULL outer
  and `IID_IUnknown`. `AddRef`/`Release` then go to the outer, and
  `QueryInterface(IID_IUnknown)` returns this object's own inner unknown.
- The control must implement `IOleControl`; without it `AddOLEObject` fails
  with `E_FAIL`.
- PowerPoint draws the slide picture from `IDataObject::GetData` for
  `CF_ENHMETAFILE` (14) and `CF_METAFILEPICT` (3); refusing both shows the
  red-X placeholder.
- `CreateEnhMetaFile` takes its frame in 0.01 mm units, not pixels.
- In a slide show, `DoVerb(-5)` activates in place through
  `IOleInPlaceSite::GetWindowContext`; its clip rect and `OLEINPLACEFRAMEINFO`
  are required out parameters.
- `GetMiscStatus` returns `0x20181` (`OLEMISC_INSIDEOUT`,
  `OLEMISC_ACTIVATEWHENVISIBLE`, `OLEMISC_SETCLIENTSITEFIRST`,
  `OLEMISC_RECOMPOSEONRESIZE`).

## Limits

- The construction is fixed: four points, the circle, the line and E. No zoom,
  panning, new objects or property panel.
- `IDispatch` is implemented but exposes no properties or methods; there are
  no events (`IConnectionPointContainer`).
- The still picture is refreshed when a drag ends, not while it runs.

## Test evidence

Verified on Windows with 64-bit PowerPoint 16.0.4266.1001 and the MSVC 2022
build tools:

- `AddOLEObject(60, 60, 400, 300, "GeoBoard.Control")` inserts `GeoBoard1`.
- In a slide show, real mouse input (posted mouse messages to
  `GeoBoardControlWindow`) drags B from `(1.2, 1.4)` to `(3.71, -1.13)`; the
  exported slide shows the moved construction.
- Saving and reopening the deck restores the dragged points (same exported
  picture before and after, byte for byte).
- In Normal view, single and double clicks do not call `DoVerb`; the control
  window is never created. In a slide show PowerPoint calls `DoVerb(-5)` and
  creates it.
