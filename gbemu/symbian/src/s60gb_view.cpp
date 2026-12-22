/*
 * s60gb_view.cpp - full-screen game view: emulation loop, input,
 * rendering, ROM browser, battery saves, save states and settings.
 */
#include <eikenv.h>
#include <eikappui.h>
#include <eikmenub.h>
#include <e32keys.h>
#include <hal.h>
#include <badesca.h>
#include <bautils.h>
#include <aknlistquerydialog.h>
#include <aknmessagequerydialog.h>
#include <aknnotewrappers.h>
#include <aknpopupheadingpane.h>
#include <aknlists.h>
#include <avkon.rsg>
#include <s60gb.rsg>

#include "s60gb.hrh"
#include "s60gb_view.h"
#include "s60gb_audio.h"
#include "unzip.h"
#include <cdsb.h>
#include <bitdev.h>
#include <bitstd.h>

const TInt KSettingsVersion = 5;
static const TInt KFFMult[4] = { 2, 3, 4, 0 };   /* 0: as fast as possible */
const TInt KAudioRate = 22050;
const TInt KAudioBufFrames = 2048;
const TInt KFrameUs = 16743;          /* 70224 dots / 4.194304 MHz */
const TInt KMaxRomSize = 8 * 1024 * 1024;
const TInt KStateSlots = 5;

_LIT(KSettingsFile, "settings.dat");
_LIT(KDrivesHeading, "Drives");
_LIT(KParentEntry, "[..]");

static const gb_u32 KPalettes[][4] =
{
    { 0xE0F8D0, 0x88C070, 0x346856, 0x081820 },   /* green */
    { 0xFFFFFF, 0xAAAAAA, 0x555555, 0x000000 },   /* grey */
    { 0xC4CFA1, 0x8B956D, 0x4D533C, 0x1F1F1F },   /* pocket */
    { 0xFFEFCE, 0xDE944A, 0xAD2921, 0x311852 }    /* warm */
};
static const TInt KPaletteCount = sizeof(KPalettes) / sizeof(KPalettes[0]);
static const char* const KPaletteNames[] = { "Green", "Grey", "Pocket", "Warm" };

enum TEntryKind { EKindFile = 0, EKindDir, EKindParent, EKindDrive };

/* ------------------------------------------------------------------ */

CFrameTimer* CFrameTimer::NewL(CS60GBView& aView)
{
    CFrameTimer* self = new (ELeave) CFrameTimer(aView);
    CleanupStack::PushL(self);
    User::LeaveIfError(self->iTimer.CreateLocal());
    CActiveScheduler::Add(self);
    CleanupStack::Pop(self);
    return self;
}

CFrameTimer::CFrameTimer(CS60GBView& aView)
    : CActive(EPriorityStandard), iView(aView)
{
}

CDsbWaiter::CDsbWaiter(CS60GBView& aView)
    : CActive(EPriorityHigh), iView(aView)
{
    CActiveScheduler::Add(this);
}

CDsbWaiter::~CDsbWaiter()
{
    Cancel();
}

void CDsbWaiter::RunL()
{
    iView.DsbDone();
}

CFrameTimer::~CFrameTimer()
{
    Cancel();
    iTimer.Close();
}

void CFrameTimer::After(TInt aMicroSeconds)
{
    if (IsActive()) return;
    iTimer.HighRes(iStatus, aMicroSeconds);
    SetActive();
}

void CFrameTimer::RunL()
{
    iView.Tick();
}

void CFrameTimer::DoCancel()
{
    iTimer.Cancel();
}

/* ------------------------------------------------------------------ */

static void AppendAscii(TDes& aDes, const char* aText)
{
    while (*aText && aDes.Length() < aDes.MaxLength()) aDes.Append((TChar)(TUint8)*aText++);
}

static void ShadowText(CGraphicsContext& aGc, const TDesC& aText, const TPoint& aPos)
{
    aGc.SetPenColor(TRgb(16, 16, 16));   /* not pure black: black is the overlay key */
    aGc.DrawText(aText, aPos + TPoint(1, 1));
    aGc.SetPenColor(KRgbWhite);
    aGc.DrawText(aText, aPos);
}

/* ------------------------------------------------------------------ */

CS60GBView* CS60GBView::NewL(const TRect& aRect)
{
    CS60GBView* self = new (ELeave) CS60GBView;
    CleanupStack::PushL(self);
    self->ConstructL(aRect);
    CleanupStack::Pop(self);
    return self;
}

CS60GBView::CS60GBView()
{
}

void CS60GBView::ConstructL(const TRect& aRect)
{
    User::LeaveIfError(iFs.Connect());
    if (HAL::Get(HALData::ENanoTickPeriod, iTickPeriodUs) != KErrNone || iTickPeriodUs <= 0)
        iTickPeriodUs = 1000;
    if (HAL::Get(HALData::EFastCounterFrequency, iFastFreq) != KErrNone || iFastFreq <= 0)
        iFastFreq = 1000000 / iTickPeriodUs;

    iGb = (gb_t*)User::AllocZL(sizeof(gb_t));
    iFb = (TUint16*)User::AllocZL(GB_LCD_W * GB_LCD_H * sizeof(TUint16));
    iAbuf = (TInt16*)User::AllocZL(KAudioBufFrames * 4);
    iScaler = (scaler_t*)User::AllocZL(sizeof(scaler_t));
    iGb->fb = iFb;
    iGb->abuf = iAbuf;
    iGb->abuf_frames = KAudioBufFrames;
    iGb->time_cb = TimeCallBack;
    iGb->user = this;

    LoadSettings();
    ApplyPalette();
    iGb->audio_rate = iSettings.iSound ? KAudioRate : 0;

    iTimer = CFrameTimer::NewL(*this);
    TRAPD(err, iAudio = CAudioOut::NewL(KAudioRate));
    if (err != KErrNone) iAudio = NULL;
    if (iAudio) iAudio->SetVolume(iSettings.iSound);

    CreateWindowL();
    SetRect(aRect);
    SetExtentToWholeScreen();
    ActivateL();
    TRAP(err, iDsa = CDirectScreenAccess::NewL(iCoeEnv->WsSession(), *iCoeEnv->ScreenDevice(), Window(), *this));
    if (err != KErrNone) iDsa = NULL;
    iDsbWaiter = new (ELeave) CDsbWaiter(*this);

    iStartup = new (ELeave) CAsyncCallBack(TCallBack(StartupCallBack, this), CActive::EPriorityLow);
    iStartup->CallBack();
}

CS60GBView::~CS60GBView()
{
    if (iTimer) iTimer->Cancel();
    SaveBattery();
    StopDsa();
    delete iDsbWaiter;
    if (iDsb) iDsb->Close();
    delete iDsb;
    delete iOvlGc;
    delete iOvlDev;
    delete iOvlBmp;
    delete iDsa;
    delete iStartup;
    delete iTimer;
    delete iAudio;
    delete iBitmap;
    User::Free(iRom);
    User::Free(iCram);
    User::Free(iScaler);
    User::Free(iAbuf);
    User::Free(iFb);
    User::Free(iGb);
    iFs.Close();
}

TInt CS60GBView::StartupCallBack(TAny* aSelf)
{
    CS60GBView* self = static_cast<CS60GBView*>(aSelf);
    if (!self->iRom) {
        TRAP_IGNORE(self->BrowseAndLoadL());
    }
    return 0;
}

gb_u32 CS60GBView::TimeCallBack(void* /*aUser*/)
{
    TTime now;
    now.UniversalTime();
    TTime epoch(TDateTime(1970, EJanuary, 0, 0, 0, 0, 0));
    TTimeIntervalSeconds secs;
    if (now.SecondsFrom(epoch, secs) != KErrNone) return 0;
    return (gb_u32)secs.Int();
}

TInt64 CS60GBView::NowUs() const
{
    return (TInt64)User::NTickCount() * iTickPeriodUs;
}

/* ------------------------------------------------------------------ */
/* Run state                                                           */

/* ------------------------------------------------------------------ */
/* Keys                                                                */

/* bit index of GB_BTN_* in the order the keys screen lists them */
static const TInt KButtonOrder[8] = { 2, 3, 1, 0, 4, 5, 7, 6 };
static const char* const KButtonNames[8] = { "Right", "Left", "Up", "Down", "A", "B", "Select", "Start" };

static void KeyName(TInt aScan, TDes& aOut)
{
    const char* name = NULL;
    switch (aScan) {
    case EStdKeyUpArrow: name = "Up"; break;
    case EStdKeyDownArrow: name = "Down"; break;
    case EStdKeyLeftArrow: name = "Left"; break;
    case EStdKeyRightArrow: name = "Right"; break;
    case EStdKeyDevice3: name = "Centre"; break;
    case EStdKeyEnter: case EStdKeyNkpEnter: name = "Enter"; break;
    case EStdKeySpace: name = "Space"; break;
    case EStdKeyBackspace: name = "Backspace"; break;
    case EStdKeyTab: name = "Tab"; break;
    case EStdKeyLeftShift: name = "Shift"; break;
    case EStdKeyRightShift: name = "Right shift"; break;
    case EStdKeyLeftCtrl: case EStdKeyRightCtrl: name = "Ctrl"; break;
    case EStdKeyLeftFunc: case EStdKeyRightFunc: name = "Fn"; break;
    case EStdKeyComma: name = ","; break;
    case EStdKeyFullStop: name = "."; break;
    case EStdKeyForwardSlash: name = "/"; break;
    case EStdKeySemiColon: name = ";"; break;
    case EStdKeySingleQuote: name = "'"; break;
    case EStdKeyHash: name = "#"; break;
    case EStdKeyNkpAsterisk: name = "*"; break;
    case EStdKeyYes: name = "Call"; break;
    case EStdKeyMenu: name = "Menu"; break;
    default: break;
    }
    if (name) {
        AppendAscii(aOut, name);
    } else if ((aScan >= 'A' && aScan <= 'Z') || (aScan >= '0' && aScan <= '9')) {
        aOut.Append(TChar(aScan));
    } else {
        aOut.AppendFormat(_L("Key %d"), aScan);
    }
}

/* A small modal box that waits for one key press and returns its scan
 * code (0 when cancelled with a softkey). */
class CKeyCapture : public CCoeControl
{
public:
    static TInt CaptureL(const TDesC& aTitle)
    {
        CKeyCapture* self = new (ELeave) CKeyCapture;
        CleanupStack::PushL(self);
        self->ConstructL(aTitle);
        self->iWait.Start();
        TInt scan = self->iScan;
        CleanupStack::PopAndDestroy(self);
        return scan;
    }
    ~CKeyCapture()
    {
        if (iOnStack) iCoeEnv->AppUi()->RemoveFromStack(this);
    }
private:
    void ConstructL(const TDesC& aTitle)
    {
        iTitle = aTitle.Left(iTitle.MaxLength());
        CreateWindowL();
        TSize screen = iCoeEnv->ScreenDevice()->SizeInPixels();
        TSize box(screen.iWidth - 40, 96);
        SetRect(TRect(TPoint(20, (screen.iHeight - box.iHeight) / 2), box));
        ActivateL();
        DrawNow();
        iCoeEnv->AppUi()->AddToStackL(this, ECoeStackPriorityDialog);
        iOnStack = ETrue;
    }
    TKeyResponse OfferKeyEventL(const TKeyEvent& aKeyEvent, TEventCode aType)
    {
        if (aType == EEventKeyDown && iWait.IsStarted()) {
            TInt scan = aKeyEvent.iScanCode;
            iScan = (scan == EStdKeyDevice0 || scan == EStdKeyDevice1) ? 0 : scan;
            iWait.AsyncStop();
        }
        return EKeyWasConsumed;
    }
    void Draw(const TRect& /*aRect*/) const
    {
        CWindowGc& gc = SystemGc();
        TRect r = Rect();
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        gc.SetBrushColor(TRgb(32, 32, 48));
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        gc.SetPenColor(KRgbWhite);
        gc.DrawRect(r);
        const CFont* font = CEikonEnv::Static()->LegendFont();
        gc.UseFont(font);
        gc.SetBrushStyle(CGraphicsContext::ENullBrush);
        TInt lineH = font->HeightInPixels() + 6;
        TInt y = r.iTl.iY + font->AscentInPixels() + 10;
        gc.DrawText(iTitle, TPoint(r.iTl.iX + 10, y));
        gc.DrawText(_L("Same key again removes it."), TPoint(r.iTl.iX + 10, y + lineH * 2));
        gc.DrawText(_L("Softkey: cancel"), TPoint(r.iTl.iX + 10, y + lineH * 3));
        gc.DiscardFont();
    }
    CActiveSchedulerWait iWait;
    TInt iScan;
    TBuf<64> iTitle;
    TBool iOnStack;
};

void CS60GBView::DefaultKeys()
{
    /* index = bit of GB_BTN_*: right, left, up, down, A, B, select, start */
    static const TInt KDefaults[8][2] = {
        { EStdKeyRightArrow, 0 },
        { EStdKeyLeftArrow, 0 },
        { EStdKeyUpArrow, 0 },
        { EStdKeyDownArrow, 0 },
        { EStdKeyDevice3, 'B' },          /* A: navi centre or B */
        { 'N', 0 },                       /* B */
        { 'M', 0 },                       /* Select */
        { EStdKeyEnter, EStdKeySpace }    /* Start */
    };
    for (TInt i = 0; i < 8; i++) {
        iSettings.iKeys[i][0] = KDefaults[i][0];
        iSettings.iKeys[i][1] = KDefaults[i][1];
    }
}

/* Pokemon mode: the two softkeys sit next to the navi key, so they become
 * Start and B (Red/Blue/Yellow mostly need only A, B and Start), and
 * Space/Enter take over opening the emulator menu. */
_LIT(KPokemonMode, "Pok\x00e9mon mode");

TBool CS60GBView::IsMenuKey(TInt aScan) const
{
    if (iSettings.iPokemonMode) return aScan == EStdKeySpace || aScan == EStdKeyEnter || aScan == EStdKeyNkpEnter;
    return EFalse;
}

TInt CS60GBView::ButtonForScanCode(TInt aScan) const
{
    TInt mask = 0;
    if (aScan == 0) return 0;
    if (iSettings.iPokemonMode) {
        if (aScan == EStdKeyDevice0) return GB_BTN_START;
        if (aScan == EStdKeyDevice1) return GB_BTN_B;
        if (IsMenuKey(aScan)) return 0;
    }
    for (TInt i = 0; i < 8; i++) {
        if (iSettings.iKeys[i][0] == aScan || iSettings.iKeys[i][1] == aScan) mask |= 1 << i;
    }
    return mask;
}

void CS60GBView::UpdateRunState()
{
    TBool run = iRom && !iMenuOpen && !iDialogOpen && !iUserPaused && !iBackground;
    if (run && !iRunning) {
        iRunning = ETrue;
        iNextFrameUs = NowUs();
        iFpsStart = iNextFrameUs;
        iFpsFrames = 0;
        iEmuFrames = 0;
        iEmuTicks = iScaleTicks = iBlitTicks = iUpdTicks = 0;
        StartDsa();
        if (iAudio && iSettings.iSound && !iTurbo) iAudio->Start();
        iTimer->Cancel();
        iTimer->After(0);
    } else if (!run && iRunning) {
        iRunning = EFalse;
        iTimer->Cancel();
        StopDsa();
        if (iAudio) iAudio->Stop();
        iGb->joy = 0;
        SaveBattery();
        DrawNow();
    }
}

void CS60GBView::SetMenuOpen(TBool aOpen)
{
    iMenuOpen = aOpen;
    UpdateRunState();
    if (aOpen) {
        /* poll until the options menu closes (see Tick) */
        iTimer->Cancel();
        iTimer->After(100000);
    } else {
        DrawNow();
    }
}

void CS60GBView::SetForeground(TBool aForeground)
{
    iBackground = !aForeground;
    UpdateRunState();
}

void CS60GBView::TogglePause()
{
    if (!iRom) return;
    iUserPaused = !iUserPaused;
    UpdateRunState();
    DrawNow();
}

void CS60GBView::Resume()
{
    iUserPaused = EFalse;
    UpdateRunState();
}

void CS60GBView::Shutdown()
{
    iTimer->Cancel();
    if (iAudio) iAudio->Stop();
    SaveBattery();
    SaveSettings();
}

/* ------------------------------------------------------------------ */
/* Emulation loop                                                      */

void CS60GBView::Tick()
{
    if (iMenuOpen) {
        CEikMenuBar* bar = CEikonEnv::Static()->AppUiFactory()->MenuBar();
        if (bar && bar->IsDisplayed()) iTimer->After(100000);
        else SetMenuOpen(EFalse);
        return;
    }
    if (!iRunning) return;
    TInt64 now = NowUs();
    TInt due = 0;

    TInt mult = iTurbo ? KFFMult[iSettings.iFFSpeed] : 1;
    if (mult == 0) {
        due = 4;
        iNextFrameUs = now;
    } else {
        TInt period = KFrameUs / mult;
        if (now - iNextFrameUs > 250000) iNextFrameUs = now;   /* far behind: resync */
        while (now >= iNextFrameUs && due < 6 * mult) {
            due++;
            iNextFrameUs += period;
        }
    }

    if (due > 0) {
        TBool rendered = EFalse;
        TUint32 t0 = User::FastCounter();
        for (TInt i = 0; i < due; i++) {
            TBool render = (i == due - 1);
            if (iTurbo && mult)
                /* fixed speed-up: draw only the frames the screen will show
                 * (every Nth), evenly spaced */
                render = (iFrameCount % (TUint32)(mult * (iDsbActive ? 2 : 1))) == 0;
            else if (iTurbo)
                render = (i == due - 1) && !(iDsbActive && iDsbWaiter->IsActive());
            else if (iSettings.iFrameskip > 0)
                render = (iFrameCount % (TUint32)(iSettings.iFrameskip + 1)) == 0;
            else if (iDsbActive)
                /* synced output shows ~30 frames/s on the E72: draw every
                 * other frame so the shown ones are evenly spaced, and skip
                 * the work for the rest */
                render = (iFrameCount & 1) == 0;
            iGb->skip_render = render ? 0 : 1;
            gb_run_frame(iGb);
            iFrameCount++;
            iEmuFrames++;
            if (iAudio && iSettings.iSound && !iTurbo) iAudio->Push(iAbuf, iGb->abuf_pos);
            iGb->abuf_pos = 0;
            if (render) rendered = ETrue;
        }
        TUint32 t1 = User::FastCounter();
        iEmuTicks += t1 - t0;
        if (rendered) {
            if (iDsbActive) {
                if (PresentDsb()) iFpsFrames++;
                iScaleTicks += User::FastCounter() - t1;
            } else {
                Blit();
                iScaleTicks += User::FastCounter() - t1;
                Present();
                iFpsFrames++;
            }
        }
    }

    if (now - iFpsStart >= 1000000) {
        TInt64 span = now - iFpsStart;
        iFps = (TInt)((TInt64)iFpsFrames * 1000000 / span);
        iEmuFps = (TInt)((TInt64)iEmuFrames * 1000000 / span);
        iEmuUs = iEmuFrames ? (TInt)((TInt64)iEmuTicks * 1000000 / iFastFreq / iEmuFrames) : 0;
        TInt64 div = (TInt64)iFastFreq * (iFpsFrames ? iFpsFrames : 1);
        iScaleUs = (TInt)((TInt64)iScaleTicks * 1000000 / div);
        iBlitUs = (TInt)((TInt64)iBlitTicks * 1000000 / div);
        iUpdUs = (TInt)((TInt64)iUpdTicks * 1000000 / div);
        iFpsFrames = iEmuFrames = 0;
        iEmuTicks = iScaleTicks = iBlitTicks = iUpdTicks = 0;
        iFpsStart = now;
    }
    if (now - iLastHousekeeping >= 4000000) {
        iLastHousekeeping = now;
        User::ResetInactivityTime();      /* keep the backlight on */
        if (iGb->cram_dirty) SaveBattery();
    }

    TInt64 wait = (iTurbo && mult == 0) ? 0 : iNextFrameUs - NowUs();
    if (wait < 0) wait = 0;
    iTimer->After((TInt)wait);
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */

void CS60GBView::SizeChanged()
{
    delete iBitmap;
    iBitmap = NULL;
    TSize size = Size();
    if (size.iWidth <= 0 || size.iHeight <= 0) return;

    TDisplayMode mode = iCoeEnv->ScreenDevice()->DisplayMode();
    iPixFormat = (mode == EColor16MU || mode == EColor16MA) ? PIX_XRGB8888 : PIX_RGB565;
    iBitmap = new CFbsBitmap;
    if (!iBitmap) return;
    if (iBitmap->Create(size, iPixFormat == PIX_XRGB8888 ? EColor16MU : EColor64K) != KErrNone) {
        delete iBitmap;
        iBitmap = NULL;
        return;
    }
    scaler_init(iScaler, size.iWidth, size.iHeight, iPixFormat, iSettings.iScaleMode);
    iBorderDirty = ETrue;
    iFullPresent = ETrue;
    Blit();
}

void CS60GBView::Blit()
{
    if (!iBitmap) return;
    iBitmap->LockHeap();
    TUint8* data = (TUint8*)iBitmap->DataAddress();
    TInt stride = CFbsBitmap::ScanLineLength(iBitmap->SizeInPixels().iWidth, iBitmap->DisplayMode());
    scaler_blit(iScaler, iFb, data, stride, iBorderDirty);
    iBitmap->UnlockHeap();
    iBorderDirty = EFalse;
}

void CS60GBView::Draw(const TRect& /*aRect*/) const
{
    CWindowGc& gc = SystemGc();
    if (iBitmap) {
        gc.BitBlt(TPoint(0, 0), iBitmap);
    } else {
        gc.SetBrushColor(KRgbBlack);
        gc.Clear();
    }

    DrawOverlay(gc);
}

void CS60GBView::DrawOverlay(CGraphicsContext& gc) const
{
    const CFont* font = CEikonEnv::Static()->LegendFont();
    gc.UseFont(font);
    gc.SetBrushStyle(CGraphicsContext::ENullBrush);
    gc.SetPenStyle(CGraphicsContext::ESolidPen);
    TInt lineH = font->HeightInPixels() + 4;
    TInt y = font->AscentInPixels() + 4;

    if (!iRom) {
        ShadowText(gc, _L("S60GB - Game Boy emulator"), TPoint(8, y));
        ShadowText(gc, _L("Left softkey: menu / Load ROM"), TPoint(8, y + lineH * 2));
        ShadowText(gc, _L("ROMs: E:\\GB\\ (.gb .gbc .zip)"), TPoint(8, y + lineH * 3));
    } else if (!iRunning && iUserPaused) {
        _LIT(KPaused, "PAUSED");
        TInt w = font->TextWidthInPixels(KPaused);
        ShadowText(gc, KPaused, TPoint((Size().iWidth - w) / 2, Size().iHeight / 2));
    }
    if (iOsd.Length() && NowUs() < iOsdUntil) {
        ShadowText(gc, iOsd, TPoint(6, Size().iHeight - 6));
    }
    if (iSettings.iShowFps && iRom) {
        /* emulated/drawn fps, then ms per frame spent emulating / drawing */
        TBuf<64> t;
        if (iDsbActive)
            t.Format(_L("%d/%d vsync emu %d.%d scl %d.%d upd %d.%d"), iEmuFps, iFps,
                     iEmuUs / 1000, (iEmuUs / 100) % 10, iScaleUs / 1000, (iScaleUs / 100) % 10,
                     iUpdUs / 1000, (iUpdUs / 100) % 10);
        else
            t.Format(_L("%d/%d fps emu %d.%d scl %d.%d blt %d.%d upd %d.%d"), iEmuFps, iFps,
                     iEmuUs / 1000, (iEmuUs / 100) % 10, iScaleUs / 1000, (iScaleUs / 100) % 10,
                     iBlitUs / 1000, (iBlitUs / 100) % 10, iUpdUs / 1000, (iUpdUs / 100) % 10);
        TInt w = font->TextWidthInPixels(t);
        TPoint pos(Size().iWidth - w - 4, y);
        /* solid box so the numbers stay readable over any picture */
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        gc.SetBrushColor(TRgb(16, 16, 16));
        gc.SetPenStyle(CGraphicsContext::ENullPen);
        gc.DrawRect(TRect(pos.iX - 4, 0, Size().iWidth, y + font->DescentInPixels() + 3));
        gc.SetBrushStyle(CGraphicsContext::ENullBrush);
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        ShadowText(gc, t, pos);
    }
    gc.DiscardFont();
}

/* ------------------------------------------------------------------ */
/* Direct screen access                                                */

void CS60GBView::StartDsa()
{
    if (!iDsa || iDsaActive || iSettings.iDisplay == 2) return;
    TRAPD(err, iDsa->StartL());
    if (err != KErrNone) return;
    CFbsBitGc* gc = iDsa->Gc();
    RRegion* region = iDsa->DrawingRegion();
    if (!gc || !region) { iDsa->Cancel(); return; }
    gc->SetClippingRegion(region);
    iDsaActive = ETrue;
    iFullPresent = ETrue;   /* menus may have drawn over the borders */
    /* vsync mode needs the whole screen to ourselves */
    if (iSettings.iDisplay == 0 && !iDsbFailed && region->Count() == 1 &&
        region->BoundingRect() == TRect(PositionRelativeToScreen(), Size()))
        StartDsb();
}

void CS60GBView::StopDsa()
{
    TBool hadDsb = iDsbActive;
    StopDsb();
    if (iDsa && iDsaActive) iDsa->Cancel();
    iDsaActive = EFalse;
    if (hadDsb) Blit();     /* the window redraw shows the bitmap */
}

/* ------------------------------------------------------------------ */
/* Direct screen bitmap: scale straight into display memory, and the   */
/* display driver flips at refresh (no tearing, no extra copy).        */

void CS60GBView::StartDsb()
{
    if (PositionRelativeToScreen() != TPoint(0, 0)) return;
    if (!iDsb) {
        TRAPD(err, iDsb = CDirectScreenBitmap::NewL());
        if (err != KErrNone) { iDsb = NULL; iDsbFailed = ETrue; return; }
    }
    TInt err = iDsb->Create(TRect(Size()), CDirectScreenBitmap::EDoubleBuffer);
    if (err != KErrNone) {
        iDsb->Close();
        iDsbFailed = ETrue;
        ShowOsd(_L("Vsync not supported, using Direct"));
        return;
    }
    iDsbActive = ETrue;
    iDsbClear = 3;          /* clear the borders in each buffer */
    iDsbSkipped = 0;
    iDsbPending = EFalse;
    iOvlInDsb = EFalse;
}

void CS60GBView::StopDsb()
{
    if (!iDsbActive) return;
    iDsbWaiter->Cancel();   /* waits for an update in flight */
    iDsb->Close();
    iDsbActive = EFalse;
    iFullPresent = ETrue;
}

void CS60GBView::DsbDone()
{
    iUpdTicks += User::FastCounter() - iDsbStart;
    /* the display is free: show the frame that had to wait, right away */
    if (iDsbPending && iDsbActive && iRunning) {
        iDsbPending = EFalse;
        TUint32 t0 = User::FastCounter();
        if (PresentDsb()) iFpsFrames++;
        iScaleTicks += User::FastCounter() - t0;
    }
}

TBool CS60GBView::PresentDsb()
{
    if (iDsbWaiter->IsActive()) {   /* previous frame not shown yet */
        iDsbSkipped++;
        iDsbPending = ETrue;
        return EFalse;
    }
    iDsbPending = EFalse;
    TAcceleratedBitmapInfo info;
    if (iDsb->BeginUpdate(info) != KErrNone) {
        StopDsb();
        iDsbFailed = ETrue;
        return EFalse;
    }
    TDisplayMode want = iPixFormat == PIX_XRGB8888 ? EColor16MU : EColor64K;
    TInt bpp = iPixFormat == PIX_XRGB8888 ? 4 : 2;
    TBool ok = info.iAddress && info.iSize == Size() && info.iLinePitch >= info.iSize.iWidth * bpp &&
        (info.iDisplayMode == want || (want == EColor16MU && info.iDisplayMode == EColor16MA));
    if (ok) {
        scaler_blit(iScaler, iFb, info.iAddress, info.iLinePitch, iDsbClear > 0);
        if (iDsbClear > 0) iDsbClear--;
        CompositeOverlay(info.iAddress, info.iLinePitch);
    }
    iDsbStart = User::FastCounter();
    iDsb->EndUpdate(iDsbWaiter->Status());
    iDsbWaiter->Go();
    if (!ok) {
        /* a layout we do not understand: fall back to plain direct drawing */
        StopDsb();
        iDsbFailed = ETrue;
        ShowOsd(_L("Vsync not supported, using Direct"));
        return EFalse;
    }
    return ETrue;
}

/* Overlay text is drawn into a bitmap only when it changes, then the
 * non-black pixels of its top and bottom strips are copied over the frame. */
void CS60GBView::CompositeOverlay(TUint8* aDst, TInt aPitch)
{
    TBool osd = iOsd.Length() && NowUs() < iOsdUntil;
    if (!(iSettings.iShowFps && iRom) && !osd) {
        if (iOvlInDsb) iDsbClear = 3;   /* wipe text left in the borders */
        iOvlInDsb = EFalse;
        return;
    }
    iOvlInDsb = ETrue;
    TSize size = Size();
    TDisplayMode mode = iPixFormat == PIX_XRGB8888 ? EColor16MU : EColor64K;
    if (!iOvlBmp || iOvlBmp->SizeInPixels() != size || iOvlBmp->DisplayMode() != mode) {
        delete iOvlGc; iOvlGc = NULL;
        delete iOvlDev; iOvlDev = NULL;
        delete iOvlBmp; iOvlBmp = NULL;
        iOvlKey.Zero();
        iOvlBmp = new CFbsBitmap;
        if (!iOvlBmp || iOvlBmp->Create(size, mode) != KErrNone) { delete iOvlBmp; iOvlBmp = NULL; return; }
        TRAPD(err, iOvlDev = CFbsBitmapDevice::NewL(iOvlBmp));
        if (err == KErrNone) err = iOvlDev->CreateContext(iOvlGc);
        if (err != KErrNone) {
            delete iOvlDev; iOvlDev = NULL;
            delete iOvlBmp; iOvlBmp = NULL;
            return;
        }
    }
    TBuf<96> key;
    if (iSettings.iShowFps) key.Format(_L("%d %d %d %d %d %d|"), iEmuFps, iFps, iEmuUs / 100, iScaleUs / 100, iUpdUs / 100, iDsbActive);
    if (osd) key.Append(iOsd.Left(key.MaxLength() - key.Length()));
    if (key != iOvlKey) {
        iOvlGc->SetBrushColor(KRgbBlack);
        iOvlGc->SetBrushStyle(CGraphicsContext::ESolidBrush);
        iOvlGc->Clear();
        DrawOverlay(*iOvlGc);
        iOvlKey = key;
    }
    TInt lineH = CEikonEnv::Static()->LegendFont()->HeightInPixels() + 8;
    if (lineH > size.iHeight / 2) lineH = size.iHeight / 2;
    iOvlBmp->LockHeap();
    const TUint8* src = (const TUint8*)iOvlBmp->DataAddress();
    TInt srcPitch = CFbsBitmap::ScanLineLength(size.iWidth, mode);
    /* over the game image only text pixels are copied; in the borders
     * everything is, so old text there is overwritten */
    for (TInt y = 0; y < size.iHeight; y++) {
        if (y == lineH) y = size.iHeight - lineH;
        TInt x0 = iScaler->out_x, x1 = iScaler->out_x + iScaler->out_w;
        if (y < iScaler->out_y || y >= iScaler->out_y + iScaler->out_h) x0 = x1 = size.iWidth;
        if (mode == EColor16MU) {
            const TUint32* s32 = (const TUint32*)(src + y * srcPitch);
            TUint32* d32 = (TUint32*)(aDst + y * aPitch);
            for (TInt x = 0; x < size.iWidth; x++)
                if ((x < x0 || x >= x1) || (s32[x] & 0xFFFFFF)) d32[x] = s32[x];
        } else {
            const TUint16* s16 = (const TUint16*)(src + y * srcPitch);
            TUint16* d16 = (TUint16*)(aDst + y * aPitch);
            for (TInt x = 0; x < size.iWidth; x++)
                if ((x < x0 || x >= x1) || s16[x]) d16[x] = s16[x];
        }
    }
    iOvlBmp->UnlockHeap();
}

void CS60GBView::Restart(RDirectScreenAccess::TTerminationReasons /*aReason*/)
{
    if (iRunning) StartDsa();
}

void CS60GBView::AbortNow(RDirectScreenAccess::TTerminationReasons /*aReason*/)
{
    StopDsb();
    if (iDsa) iDsa->Cancel();
    iDsaActive = EFalse;
}

void CS60GBView::Present()
{
    TUint32 t0 = User::FastCounter();
    if (iDsaActive && iBitmap) {
        CFbsBitGc* gc = iDsa->Gc();
        TPoint origin = PositionRelativeToScreen();
        TSize size = Size();
        TBool osd = iOsd.Length() && NowUs() < iOsdUntil;
        TBool overlay = iSettings.iShowFps || osd;
        TRegionFix<4> area;
        if (iFullPresent) {
            area.AddRect(TRect(size));
            iFullPresent = EFalse;
        } else {
            /* only the game image changes; plus the text strips while the
             * overlay is (or just was) visible */
            area.AddRect(TRect(TPoint(iScaler->out_x, iScaler->out_y),
                               TSize(iScaler->out_w, iScaler->out_h)));
            if (overlay || iOverlayShown) {
                TInt lineH = CEikonEnv::Static()->LegendFont()->HeightInPixels() + 8;
                area.AddRect(TRect(0, 0, size.iWidth, lineH));
                area.AddRect(TRect(0, size.iHeight - lineH, size.iWidth, size.iHeight));
            }
        }
        if (area.CheckError()) {
            area.Clear();
            area.AddRect(TRect(size));
        }
        for (TInt i = 0; i < area.Count(); i++) {
            const TRect& r = area.RectangleList()[i];
            gc->BitBlt(origin + r.iTl, iBitmap, r);
        }
        if (overlay) {
            gc->SetOrigin(origin);
            DrawOverlay(*gc);
            gc->SetOrigin(TPoint(0, 0));
        }
        iOverlayShown = overlay;
        TUint32 t1 = User::FastCounter();
        iBlitTicks += t1 - t0;
        area.Offset(origin);
        iDsa->ScreenDevice()->Update(area);
        iUpdTicks += User::FastCounter() - t1;
    } else {
        DrawNow();
        iCoeEnv->WsSession().Flush();
        iBlitTicks += User::FastCounter() - t0;
    }
}

void CS60GBView::ShowOsd(const TDesC& aText)
{
    iOsd = aText.Left(iOsd.MaxLength());
    iOsdUntil = NowUs() + 2000000;
    if (!iRunning) DrawNow();
}

/* ------------------------------------------------------------------ */
/* Input                                                               */

TKeyResponse CS60GBView::OfferKeyEventL(const TKeyEvent& aKeyEvent, TEventCode aType)
{
    if (iMenuOpen || iDialogOpen) return EKeyWasNotConsumed;

    if (aType == EEventKey) {
        if (iSettings.iPokemonMode) {
            /* softkeys are game buttons (handled on key down/up below) */
            if (IsMenuKey(aKeyEvent.iScanCode) && aKeyEvent.iRepeats == 0) OpenMenuL();
            return EKeyWasConsumed;
        }
        if (aKeyEvent.iCode == EKeyDevice0) { OpenMenuL(); return EKeyWasConsumed; }
        if (aKeyEvent.iCode == EKeyDevice1) { TogglePause(); return EKeyWasConsumed; }
        return EKeyWasConsumed;
    }

    TInt btn = ButtonForScanCode(aKeyEvent.iScanCode);
    if (aType == EEventKeyDown) {
        if (btn) {
            if (!(iGb->joy & btn)) iGb->io[0x0F] |= GB_INT_JOYPAD;
            iGb->joy |= (gb_u8)btn;
        } else if (aKeyEvent.iScanCode == 'Q') {
            ToggleFastForward();
        } else if (aKeyEvent.iScanCode == 'P') {
            TogglePause();
        }
    } else if (aType == EEventKeyUp) {
        if (btn) iGb->joy &= (gb_u8)~btn;
    }
    return EKeyWasConsumed;
}

void CS60GBView::OpenMenuL()
{
    SetMenuOpen(ETrue);
    CEikonEnv::Static()->AppUiFactory()->MenuBar()->TryDisplayMenuBarL();
}

/* ------------------------------------------------------------------ */
/* ROM loading                                                         */

TBool CS60GBView::ListDirL(const TDesC& aDir, CDesCArray& aShown, CDesCArray& aNames, RArray<TInt>& aKinds)
{
    if (aDir.Length() == 0) {
        TDriveList list;
        User::LeaveIfError(iFs.DriveList(list));
        for (TInt d = 0; d < KMaxDrives; d++) {
            if (!list[d]) continue;
            TChar c;
            if (RFs::DriveToChar(d, c) != KErrNone) continue;
            if (c == 'Z' || c == 'D') continue;
            TBuf<4> name;
            name.Append(c);
            name.Append(_L(":\\"));
            aShown.AppendL(name);
            aNames.AppendL(name);
            aKinds.AppendL(EKindDrive);
        }
        return ETrue;
    }

    TFileName pattern(aDir);
    pattern.Append('*');
    CDir* entries = NULL;
    if (iFs.GetDir(pattern, KEntryAttNormal | KEntryAttDir, ESortByName | EDirsFirst, entries) != KErrNone)
        return EFalse;
    CleanupStack::PushL(entries);

    aShown.AppendL(KParentEntry);
    aNames.AppendL(KParentEntry);
    aKinds.AppendL(EKindParent);

    for (TInt i = 0; i < entries->Count(); i++) {
        const TEntry& e = (*entries)[i];
        if (e.IsDir()) {
            if (e.IsHidden() || e.IsSystem()) continue;
            HBufC* shown = HBufC::NewLC(e.iName.Length() + 2);
            TPtr p = shown->Des();
            p.Append('[');
            p.Append(e.iName);
            p.Append(']');
            aShown.AppendL(*shown);
            CleanupStack::PopAndDestroy(shown);
            aNames.AppendL(e.iName);
            aKinds.AppendL(EKindDir);
        } else {
            TParsePtrC parse(e.iName);
            TPtrC ext = parse.Ext();
            if (ext.CompareF(_L(".gb")) == 0 || ext.CompareF(_L(".gbc")) == 0 ||
                ext.CompareF(_L(".cgb")) == 0 || ext.CompareF(_L(".sgb")) == 0 ||
                ext.CompareF(_L(".zip")) == 0) {
                aShown.AppendL(e.iName);
                aNames.AppendL(e.iName);
                aKinds.AppendL(EKindFile);
            }
        }
    }
    CleanupStack::PopAndDestroy(entries);
    return ETrue;
}

void CS60GBView::BrowseAndLoadL()
{
    iDialogOpen = ETrue;
    UpdateRunState();

    TFileName dir(iSettings.iLastDir);
    if (dir.Length() == 0 || !BaflUtils::PathExists(iFs, dir)) {
        const TText* const KDefaults[] = {
            _S("E:\\GB\\"), _S("E:\\Roms\\"), _S("E:\\Data\\GB\\"), _S("C:\\Data\\GB\\"),
            _S("E:\\"), _S("C:\\Data\\")
        };
        dir.Zero();
        for (TUint i = 0; i < sizeof(KDefaults) / sizeof(KDefaults[0]); i++) {
            TPtrC candidate(KDefaults[i]);
            if (BaflUtils::PathExists(iFs, candidate)) { dir = candidate; break; }
        }
    }

    TFileName chosen;
    TInt err = KErrNone;
    for (;;) {
        CDesCArrayFlat* shown = new (ELeave) CDesCArrayFlat(16);
        CleanupStack::PushL(shown);
        CDesCArrayFlat* names = new (ELeave) CDesCArrayFlat(16);
        CleanupStack::PushL(names);
        RArray<TInt> kinds;
        CleanupClosePushL(kinds);

        TBool listed = EFalse;
        TRAP(err, listed = ListDirL(dir, *shown, *names, kinds));
        if (err != KErrNone || !listed) {
            CleanupStack::PopAndDestroy(3);
            if (dir.Length() == 0) break;  /* even the drive list failed */
            dir.Zero();                    /* fall back to the drive list */
            continue;
        }

        TInt index = 0;
        CAknListQueryDialog* dlg = new (ELeave) CAknListQueryDialog(&index);
        dlg->PrepareLC(R_S60GB_LIST_QUERY);
        dlg->SetItemTextArray(shown);
        dlg->SetOwnershipType(ELbmDoesNotOwnItemArray);
        if (dlg->QueryHeading()) {
            if (dir.Length()) dlg->QueryHeading()->SetTextL(dir);
            else dlg->QueryHeading()->SetTextL(TPtrC(KDrivesHeading));
        }
        TInt ok = dlg->RunLD();

        TInt kind = ok ? kinds[index] : -1;
        TFileName name;
        if (ok) name = (*names)[index];
        CleanupStack::PopAndDestroy(3);

        if (!ok) break;
        if (kind == EKindParent) {
            if (dir.Length() <= 3) dir.Zero();
            else {
                dir.SetLength(dir.Length() - 1);
                TInt p = dir.LocateReverse('\\');
                dir.SetLength(p + 1);
            }
        } else if (kind == EKindDrive) {
            dir = name;
        } else if (kind == EKindDir) {
            if (dir.Length() + name.Length() + 1 <= dir.MaxLength()) {
                dir.Append(name);
                dir.Append('\\');
            }
        } else {
            chosen = dir;
            chosen.Append(name);
            break;
        }
    }

    iDialogOpen = EFalse;
    if (chosen.Length()) {
        iSettings.iLastDir = dir;
        SaveSettings();
        TRAP(err, LoadRomL(chosen));
        if (err != KErrNone) {
            TBuf<64> msg;
            msg.Format(_L("Cannot load ROM (%d)"), err);
            TRAP_IGNORE(ShowNoteL(msg, ETrue));
        }
    }
    UpdateRunState();
    DrawNow();
}

void CS60GBView::UnloadRom()
{
    if (!iRom) return;
    iTimer->Cancel();
    iRunning = EFalse;
    SaveBattery();
    User::Free(iRom);
    User::Free(iCram);
    iRom = NULL;
    iCram = NULL;
    iGb->rom = NULL;
    iGb->cram = NULL;
}

void CS60GBView::LoadRomL(const TDesC& aPath)
{
    UnloadRom();

    RFile file;
    User::LeaveIfError(file.Open(iFs, aPath, EFileRead | EFileShareReadersOnly));
    CleanupClosePushL(file);
    TInt size = 0;
    User::LeaveIfError(file.Size(size));
    if (size < 22 || size > KMaxRomSize) {
        CleanupStack::PopAndDestroy(&file);
        ShowNoteL(_L("Not a Game Boy ROM"), ETrue);
        return;
    }
    TUint8* data = (TUint8*)User::AllocL(size);
    CleanupStack::PushL(data);
    TPtr8 ptr(data, size);
    User::LeaveIfError(file.Read(ptr, size));
    if (ptr.Length() != size) User::Leave(KErrCorrupt);

    TUint8* rom = data;
    if (TParsePtrC(aPath).Ext().CompareF(_L(".zip")) == 0) {
        gb_u32 entry = 0, romSize = 0;
        TInt r = unzip_find_rom(data, size, &entry, &romSize);
        if (r != UNZIP_OK || romSize < 0x8000 || romSize > (gb_u32)KMaxRomSize) {
            CleanupStack::PopAndDestroy(2);   /* data, file */
            ShowNoteL(r == UNZIP_ERR_NOROM ? _L("No ROM in zip") : _L("Unsupported zip file"), ETrue);
            return;
        }
        rom = (TUint8*)User::AllocL(romSize);
        if (unzip_extract(data, size, entry, rom, romSize) != UNZIP_OK) {
            User::Free(rom);
            CleanupStack::PopAndDestroy(2);
            ShowNoteL(_L("Corrupt zip file"), ETrue);
            return;
        }
        CleanupStack::PopAndDestroy(data);
        CleanupStack::PushL(rom);
        size = romSize;
    }
    if (size < 0x8000) {
        CleanupStack::PopAndDestroy(2);
        ShowNoteL(_L("Not a Game Boy ROM"), ETrue);
        return;
    }
    TUint8* cram = (TUint8*)User::AllocZL(gb_cram_alloc_size(rom, size));
    CleanupStack::Pop(rom);
    CleanupStack::PopAndDestroy(&file);

    Mem::FillZ(iGb->rtc_regs, sizeof(iGb->rtc_regs));
    iGb->rtc_last = 0;
    iGb->rom = rom;
    iGb->rom_size = size;
    iGb->cram = cram;
    if (gb_load_rom(iGb, 1) != GB_OK) {
        iGb->rom = NULL;
        iGb->cram = NULL;
        User::Free(rom);
        User::Free(cram);
        ShowNoteL(_L("Unsupported cartridge type"), ETrue);
        return;
    }
    iRom = rom;
    iCram = cram;
    iRomPath = aPath;
    iGb->audio_rate = iSettings.iSound ? KAudioRate : 0;
    LoadBattery();

    char title[17];
    gb_title(iGb, title);
    TBuf<40> t;
    AppendAscii(t, title);
    if (gb_is_cgb(iGb)) t.Append(_L(" (Color)"));
    ShowOsd(t);
    iUserPaused = EFalse;
    iFrameCount = 0;
}

/* ------------------------------------------------------------------ */
/* Saves                                                               */

void CS60GBView::MakeSidePath(const TDesC& aExt, TFileName& aOut) const
{
    TParsePtrC parse(iRomPath);
    aOut = parse.DriveAndPath();
    aOut.Append(parse.Name());
    aOut.Append(aExt);
}

void CS60GBView::LoadBattery()
{
    TUint32 n = gb_save_size(iGb);
    if (!n) return;
    TFileName path;
    MakeSidePath(_L(".sav"), path);
    RFile f;
    if (f.Open(iFs, path, EFileRead | EFileShareReadersOnly) != KErrNone) return;
    TPtr8 ram(iGb->cram, n);
    f.Read(ram, n);
    if (iGb->has_rtc) {
        TBuf8<48> rtc;
        if (f.Read(rtc, 48) == KErrNone && rtc.Length() == 48)
            gb_rtc_load(iGb, (const gb_u8*)rtc.Ptr());
    }
    f.Close();
    iGb->cram_dirty = 0;
}

void CS60GBView::SaveBattery()
{
    if (!iRom || !iGb->cram_dirty) return;
    TUint32 n = gb_save_size(iGb);
    if (!n) { iGb->cram_dirty = 0; return; }
    TFileName path;
    MakeSidePath(_L(".sav"), path);
    RFile f;
    if (f.Replace(iFs, path, EFileWrite) != KErrNone) return;
    f.Write(TPtrC8(iGb->cram, n));
    if (iGb->has_rtc) {
        TUint8 rtc[48];
        gb_rtc_save(iGb, rtc);
        f.Write(TPtrC8(rtc, 48));
    }
    f.Close();
    iGb->cram_dirty = 0;
}

void CS60GBView::SaveStateL()
{
    if (!iRom) return;
    TUint32 n = gb_state_size(iGb);
    TUint8* buf = (TUint8*)User::AllocL(n);
    CleanupStack::PushL(buf);
    gb_state_save(iGb, buf);
    TBuf<8> ext;
    ext.Format(_L(".ss%d"), iSettings.iSlot);
    TFileName path;
    MakeSidePath(ext, path);
    RFile f;
    User::LeaveIfError(f.Replace(iFs, path, EFileWrite));
    CleanupClosePushL(f);
    User::LeaveIfError(f.Write(TPtrC8(buf, n)));
    CleanupStack::PopAndDestroy(2);
    TBuf<32> msg;
    msg.Format(_L("Saved to slot %d"), iSettings.iSlot + 1);
    ShowOsd(msg);
    SaveBattery();
}

void CS60GBView::LoadStateL()
{
    if (!iRom) return;
    TBuf<8> ext;
    ext.Format(_L(".ss%d"), iSettings.iSlot);
    TFileName path;
    MakeSidePath(ext, path);
    RFile f;
    if (f.Open(iFs, path, EFileRead | EFileShareReadersOnly) != KErrNone) {
        ShowOsd(_L("Slot is empty"));
        return;
    }
    CleanupClosePushL(f);
    TUint32 n = gb_state_size(iGb);
    TUint8* buf = (TUint8*)User::AllocL(n);
    CleanupStack::PushL(buf);
    TPtr8 ptr(buf, n);
    User::LeaveIfError(f.Read(ptr, n));
    TInt bad = (TUint32)ptr.Length() != n || gb_state_load(iGb, buf, n) != 0;
    CleanupStack::PopAndDestroy(2);
    if (bad) {
        ShowOsd(_L("State is incompatible"));
    } else {
        TBuf<32> msg;
        msg.Format(_L("Loaded slot %d"), iSettings.iSlot + 1);
        ShowOsd(msg);
        iGb->cram_dirty = 1;
    }
}

void CS60GBView::ResetL()
{
    if (!iRom) return;
    SaveBattery();
    gb_reset(iGb);
    ShowOsd(_L("Reset"));
}

/* ------------------------------------------------------------------ */
/* Dialogs                                                             */

void CS60GBView::ShowNoteL(const TDesC& aText, TBool aError)
{
    TBool wasOpen = iDialogOpen;
    iDialogOpen = ETrue;
    UpdateRunState();
    if (aError) {
        CAknErrorNote* note = new (ELeave) CAknErrorNote(ETrue);
        note->ExecuteLD(aText);
    } else {
        CAknInformationNote* note = new (ELeave) CAknInformationNote(ETrue);
        note->ExecuteLD(aText);
    }
    iDialogOpen = wasOpen;
    UpdateRunState();
}

void CS60GBView::ShowHelpL()
{
    HBufC* buf = HBufC::NewLC(1024);
    TPtr text = buf->Des();
    for (TInt i = 0; i < 8; i++) {
        TBuf<64> line;
        ButtonKeysText(KButtonOrder[i], line);
        text.Append(line);
        text.Append('\n');
    }
    if (iSettings.iPokemonMode) {
        text.Append(KPokemonMode);
        text.Append(_L(": on\n"));
    }
    text.Append(_L("Fast forward (toggle): Q, speed in Settings\n"));
    text.Append(iSettings.iPokemonMode ? _L("Pause: P\nMenu: Space or Enter\n") : _L("Pause: P or right softkey\nMenu: left softkey\n"));
    text.Append(_L(
                   "(a letter bound to a button loses its shortcut)\n\n"
                   "Change keys in Menu > Keys.\n\n"
                   "Put ROMs (.gb .gbc .zip) in E:\\GB\\. Battery saves (.sav) and states "
                   "(.ss0-.ss4) are written next to the ROM."));
    iDialogOpen = ETrue;
    UpdateRunState();
    TRAPD(err,
        CAknMessageQueryDialog* dlg = CAknMessageQueryDialog::NewL(text);
        dlg->PrepareLC(R_AVKON_MESSAGE_QUERY_DIALOG);
        dlg->SetHeaderTextL(_L("Help"));
        dlg->RunLD();
    );
    CleanupStack::PopAndDestroy(buf);
    iDialogOpen = EFalse;
    UpdateRunState();
    User::LeaveIfError(err);
}

/* ------------------------------------------------------------------ */
/* Settings                                                            */

void CS60GBView::ButtonKeysText(TInt aButton, TDes& aText) const
{
    AppendAscii(aText, KButtonNames[aButton]);
    aText.Append(_L(": "));
    TInt n = 0;
    if (iSettings.iPokemonMode && (1 << aButton) == GB_BTN_START) { aText.Append(_L("Left softkey")); n++; }
    if (iSettings.iPokemonMode && (1 << aButton) == GB_BTN_B) { aText.Append(_L("Right softkey")); n++; }
    for (TInt k = 0; k < 2; k++) {
        TInt scan = iSettings.iKeys[aButton][k];
        if (!scan || IsMenuKey(scan)) continue;
        if (n++) aText.Append(_L(", "));
        KeyName(scan, aText);
    }
    if (!n) aText.Append(_L("(none)"));
}

/* The new key becomes the button's first key and the old first key its
 * second; a key the button already has is removed. A key belongs to one
 * button only. */
void CS60GBView::BindKey(TInt aButton, TInt aScan)
{
    TInt* keys = iSettings.iKeys[aButton];
    if (keys[0] == aScan || keys[1] == aScan) {
        if (keys[0] == aScan) keys[0] = keys[1];
        keys[1] = 0;
        return;
    }
    for (TInt b = 0; b < 8; b++) {
        TInt* other = iSettings.iKeys[b];
        if (other[1] == aScan) other[1] = 0;
        if (other[0] == aScan) { other[0] = other[1]; other[1] = 0; }
    }
    keys[1] = keys[0];
    keys[0] = aScan;
}

void CS60GBView::ShowKeysL()
{
    iDialogOpen = ETrue;
    UpdateRunState();
    TRAPD(err, ShowKeysInnerL());
    iDialogOpen = EFalse;
    UpdateRunState();
    User::LeaveIfError(err);
}

void CS60GBView::ShowKeysInnerL()
{
    const TInt count = 10;  /* Pokemon mode + 8 buttons + reset */
    TInt index = 0;
    for (;;) {
        CDesCArrayFlat* items = new (ELeave) CDesCArrayFlat(count);
        CleanupStack::PushL(items);
        TBuf<48> mode(KPokemonMode);
        mode.Append(iSettings.iPokemonMode ? _L(": On") : _L(": Off"));
        items->AppendL(mode);
        for (TInt i = 0; i < 8; i++) {
            TBuf<48> text;
            ButtonKeysText(KButtonOrder[i], text);
            items->AppendL(text);
        }
        items->AppendL(_L("Reset to defaults"));
        TInt chosen = index;
        CAknListQueryDialog* dlg = new (ELeave) CAknListQueryDialog(&chosen);
        dlg->PrepareLC(R_S60GB_SETTINGS_QUERY);
        dlg->SetItemTextArray(items);
        dlg->SetOwnershipType(ELbmDoesNotOwnItemArray);
        if (dlg->QueryHeading()) dlg->QueryHeading()->SetTextL(_L("Keys"));
        if (dlg->ListBox()) dlg->ListBox()->SetCurrentItemIndex(index);
        TInt ok = dlg->RunLD();
        CleanupStack::PopAndDestroy(items);
        if (!ok || chosen < 0 || chosen >= count) break;
        index = chosen;
        if (index == 0) {
            iSettings.iPokemonMode = !iSettings.iPokemonMode;
        } else if (index == count - 1) {
            DefaultKeys();
        } else {
            TInt button = KButtonOrder[index - 1];
            TBuf<64> title(_L("Press a key for "));
            AppendAscii(title, KButtonNames[button]);
            TInt scan = CKeyCapture::CaptureL(title);
            if (!scan) continue;
            BindKey(button, scan);
        }
        SaveSettings();
    }
}

void CS60GBView::ToggleFastForward()
{
    iTurbo = !iTurbo;
    iNextFrameUs = NowUs();
    if (iAudio && iSettings.iSound) {
        if (iTurbo) iAudio->Stop();
        else if (iRunning) iAudio->Start();
    }
    TBuf<32> t;
    if (!iTurbo) t = _L("Normal speed");
    else if (KFFMult[iSettings.iFFSpeed]) t.Format(_L("Fast forward %dx"), KFFMult[iSettings.iFFSpeed]);
    else t = _L("Fast forward max");
    ShowOsd(t);
}

void CS60GBView::ShowSettingsL()
{
    iDialogOpen = ETrue;
    UpdateRunState();
    TRAPD(err, ShowSettingsInnerL());
    iDialogOpen = EFalse;
    UpdateRunState();
    User::LeaveIfError(err);
}

/* A list of "Name: value" rows; selecting a row changes its value and
 * the list reopens on the same row, until Done. */
void CS60GBView::ShowSettingsInnerL()
{
    static const TInt KCmds[] = { ECmdScaling, ECmdSound, ECmdFrameskip, ECmdFFSpeed, ECmdPalette, ECmdSlot, ECmdDisplay, ECmdShowFps };
    const TInt count = sizeof(KCmds) / sizeof(KCmds[0]);
    TInt index = 0;
    for (;;) {
        CDesCArrayFlat* items = new (ELeave) CDesCArrayFlat(count);
        CleanupStack::PushL(items);
        for (TInt i = 0; i < count; i++) {
            TBuf<40> text;
            SettingText(KCmds[i], text);
            items->AppendL(text);
        }
        TInt chosen = index;
        CAknListQueryDialog* dlg = new (ELeave) CAknListQueryDialog(&chosen);
        dlg->PrepareLC(R_S60GB_SETTINGS_QUERY);
        dlg->SetItemTextArray(items);
        dlg->SetOwnershipType(ELbmDoesNotOwnItemArray);
        if (dlg->ListBox()) dlg->ListBox()->SetCurrentItemIndex(index);
        TInt ok = dlg->RunLD();
        CleanupStack::PopAndDestroy(items);
        if (!ok || chosen < 0 || chosen >= count) break;
        index = chosen;
        CycleSetting(KCmds[index]);
    }
}

void CS60GBView::ApplyPalette()
{
    TInt p = iSettings.iPalette;
    if (p < 0 || p >= KPaletteCount) p = 0;
    gb_set_dmg_palette(iGb, KPalettes[p]);
}

void CS60GBView::CycleSetting(TInt aCommand)
{
    switch (aCommand) {
    case ECmdScaling:
        iSettings.iScaleMode = (iSettings.iScaleMode + 1) % SCALE_COUNT;
        SizeChanged();
        break;
    case ECmdSound:
        iSettings.iSound = (iSettings.iSound + 1) % 4;
        iGb->audio_rate = iSettings.iSound ? KAudioRate : 0;
        if (iAudio) iAudio->SetVolume(iSettings.iSound);
        break;
    case ECmdFrameskip:
        iSettings.iFrameskip = (iSettings.iFrameskip + 1) % 5;
        break;
    case ECmdPalette:
        iSettings.iPalette = (iSettings.iPalette + 1) % KPaletteCount;
        ApplyPalette();
        break;
    case ECmdSlot:
        iSettings.iSlot = (iSettings.iSlot + 1) % KStateSlots;
        break;
    case ECmdShowFps:
        iSettings.iShowFps = !iSettings.iShowFps;
        break;
    case ECmdFFSpeed:
        iSettings.iFFSpeed = (iSettings.iFFSpeed + 1) % 4;
        break;
    case ECmdDisplay:
        iSettings.iDisplay = (iSettings.iDisplay + 1) % 3;
        iDsbFailed = EFalse;
        StopDsa();
        if (iRunning) StartDsa();
        break;
    default:
        return;
    }
    SaveSettings();
    DrawNow();
}

void CS60GBView::SettingText(TInt aCommand, TDes& aText) const
{
    aText.Zero();
    switch (aCommand) {
    case ECmdScaling:
        aText.Append(_L("Scaling: "));
        AppendAscii(aText, scaler_mode_name(iSettings.iScaleMode));
        break;
    case ECmdSound: {
        static const char* const names[] = { "Off", "Low", "Medium", "High" };
        aText.Append(_L("Sound: "));
        AppendAscii(aText, names[iSettings.iSound & 3]);
        break;
    }
    case ECmdFrameskip:
        if (iSettings.iFrameskip == 0) aText.Append(_L("Frameskip: Auto"));
        else aText.Format(_L("Frameskip: %d"), iSettings.iFrameskip);
        break;
    case ECmdPalette:
        aText.Append(_L("Palette: "));
        AppendAscii(aText, KPaletteNames[iSettings.iPalette % KPaletteCount]);
        break;
    case ECmdSlot:
        aText.Format(_L("State slot: %d"), iSettings.iSlot + 1);
        break;
    case ECmdShowFps:
        aText.Append(iSettings.iShowFps ? _L("Show FPS: On") : _L("Show FPS: Off"));
        break;
    case ECmdFFSpeed:
        if (KFFMult[iSettings.iFFSpeed]) aText.AppendFormat(_L("Fast forward: %dx"), KFFMult[iSettings.iFFSpeed]);
        else aText.Append(_L("Fast forward: Max"));
        break;
    case ECmdDisplay:
        aText.Append(iSettings.iDisplay == 0 ? _L("Display: Vsync") :
                     iSettings.iDisplay == 1 ? _L("Display: Direct") : _L("Display: System"));
        break;
    }
}

void CS60GBView::LoadSettings()
{
    iSettings.iVersion = KSettingsVersion;
    iSettings.iScaleMode = SCALE_FIT;
    iSettings.iSound = 2;
    iSettings.iFrameskip = 0;
    iSettings.iPalette = 0;
    iSettings.iSlot = 0;
    iSettings.iShowFps = 0;
    iSettings.iDisplay = 0;
    iSettings.iFFSpeed = 0;
    iSettings.iPokemonMode = 0;
    DefaultKeys();
    iSettings.iLastDir.Zero();

    TFileName path;
    if (iFs.PrivatePath(path) != KErrNone) return;
    path.Insert(0, _L("C:"));
    path.Append(KSettingsFile);
    RFile f;
    if (f.Open(iFs, path, EFileRead | EFileShareReadersOnly) != KErrNone) return;
    TS60GBSettings loaded;
    TPckg<TS60GBSettings> pkg(loaded);
    TInt err = f.Read(pkg);
    f.Close();
    if (err != KErrNone) return;
    /* fields are only ever appended: older files are shorter
     *   v2/v3 end at iLastDir, v4 adds iFFSpeed, v5 adds iPokemonMode */
    TInt full = sizeof(TS60GBSettings);
    TInt len = pkg.Length();
    if (len == full - 2 * (TInt)sizeof(TInt) && (loaded.iVersion == 2 || loaded.iVersion == 3)) {
        loaded.iFFSpeed = 0;
        loaded.iPokemonMode = 0;
    } else if (len == full - (TInt)sizeof(TInt) && loaded.iVersion == 4) {
        loaded.iPokemonMode = 0;
    } else if (len != full) {
        return;
    }
    if (loaded.iVersion == 3 || loaded.iVersion == 4) loaded.iVersion = KSettingsVersion;
    if (loaded.iVersion == 2) {
        /* 0.3.0: display 0 direct, 1 system; direct users move to vsync,
         * which falls back to direct by itself */
        loaded.iDisplay = (loaded.iDisplay & 1) ? 2 : 0;
        loaded.iVersion = KSettingsVersion;
    }
    if (loaded.iVersion != KSettingsVersion) return;
    if (loaded.iScaleMode < 0 || loaded.iScaleMode >= SCALE_COUNT) return;
    if (loaded.iLastDir.Length() > loaded.iLastDir.MaxLength()) return;
    iSettings = loaded;
    iSettings.iSound &= 3;
    if (iSettings.iFrameskip < 0 || iSettings.iFrameskip > 4) iSettings.iFrameskip = 0;
    if (iSettings.iPalette < 0 || iSettings.iPalette >= KPaletteCount) iSettings.iPalette = 0;
    if (iSettings.iSlot < 0 || iSettings.iSlot >= KStateSlots) iSettings.iSlot = 0;
    if (iSettings.iDisplay < 0 || iSettings.iDisplay > 2) iSettings.iDisplay = 0;
    if (iSettings.iFFSpeed < 0 || iSettings.iFFSpeed > 3) iSettings.iFFSpeed = 0;
    iSettings.iPokemonMode = iSettings.iPokemonMode ? 1 : 0;
}

void CS60GBView::SaveSettings()
{
    TFileName path;
    if (iFs.PrivatePath(path) != KErrNone) return;
    iFs.CreatePrivatePath(EDriveC);
    path.Insert(0, _L("C:"));
    path.Append(KSettingsFile);
    RFile f;
    if (f.Replace(iFs, path, EFileWrite) != KErrNone) return;
    TPckgC<TS60GBSettings> pkg(iSettings);
    f.Write(pkg);
    f.Close();
}
