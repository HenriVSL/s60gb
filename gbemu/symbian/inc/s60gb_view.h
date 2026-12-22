#ifndef S60GB_VIEW_H
#define S60GB_VIEW_H

#include <coecntrl.h>
#include <e32base.h>
#include <f32file.h>
#include <fbs.h>
#include <w32std.h>

#include "gb.h"
#include "scaler.h"

class CAudioOut;
class CS60GBView;
class CDirectScreenBitmap;
class CFbsBitmapDevice;
class CFbsBitGc;

/* High-resolution one-shot timer driving the emulation loop. */
class CFrameTimer : public CActive
{
public:
    static CFrameTimer* NewL(CS60GBView& aView);
    ~CFrameTimer();
    void After(TInt aMicroSeconds);
private:
    CFrameTimer(CS60GBView& aView);
    void RunL();
    void DoCancel();
    RTimer iTimer;
    CS60GBView& iView;
};

/* Completes when a CDirectScreenBitmap update has reached the display. */
class CDsbWaiter : public CActive
{
public:
    CDsbWaiter(CS60GBView& aView);
    ~CDsbWaiter();
    TRequestStatus& Status() { return iStatus; }
    void Go() { SetActive(); }
private:
    void RunL();
    void DoCancel() {}
    CS60GBView& iView;
};

/* Persistent settings (stored in the app's private folder). */
struct TS60GBSettings
{
    TInt iVersion;
    TInt iScaleMode;     /* SCALE_* */
    TInt iSound;         /* 0 off, 1..3 volume */
    TInt iFrameskip;     /* 0 auto, 1..4 = render every Nth frame */
    TInt iPalette;
    TInt iSlot;          /* 0..4 */
    TInt iShowFps;
    TInt iDisplay;       /* 0 vsync (direct screen bitmap), 1 direct, 2 window server */
    TInt iKeys[8][2];    /* scan codes per Game Boy button (bit order of GB_BTN_*) */
    TBuf<256> iLastDir;
    TInt iFFSpeed;       /* fast forward: 0 2x, 1 3x, 2 4x, 3 as fast as possible (added in v4) */
    TInt iPokemonMode;   /* softkeys = Start/B, Space/Enter open the menu (added in v5) */
};

class CS60GBView : public CCoeControl, public MDirectScreenAccess
{
public:
    static CS60GBView* NewL(const TRect& aRect);
    ~CS60GBView();

    /* run-state inputs */
    void SetMenuOpen(TBool aOpen);
    void SetForeground(TBool aForeground);
    void TogglePause();
    void Resume();
    TBool RomLoaded() const { return iRom != NULL; }

    /* commands */
    void OpenMenuL();
    void BrowseAndLoadL();
    void SaveStateL();
    void LoadStateL();
    void ResetL();
    void ShowHelpL();
    void ShowSettingsL();
    void ShowKeysL();
    void ToggleFastForward();
    TBool FastForward() const { return iTurbo; }
    void CycleSetting(TInt aCommand);
    void SettingText(TInt aCommand, TDes& aText) const;
    void Shutdown();

    /* called by CFrameTimer */
    void Tick();
    /* called by CDsbWaiter */
    void DsbDone();

private:
    CS60GBView();
    void ConstructL(const TRect& aRect);

    /* CCoeControl */
    void Draw(const TRect& aRect) const;
    void SizeChanged();
    TKeyResponse OfferKeyEventL(const TKeyEvent& aKeyEvent, TEventCode aType);

    /* MDirectScreenAccess: draw straight to the screen while playing */
    void Restart(RDirectScreenAccess::TTerminationReasons aReason);
    void AbortNow(RDirectScreenAccess::TTerminationReasons aReason);
    void StartDsa();
    void StopDsa();
    void Present();
    void DrawOverlay(CGraphicsContext& aGc) const;
    TInt ButtonForScanCode(TInt aScan) const;
    TBool IsMenuKey(TInt aScan) const;
    void StartDsb();
    void StopDsb();
    TBool PresentDsb();
    void CompositeOverlay(TUint8* aDst, TInt aPitch);
    void DefaultKeys();
    void ShowSettingsInnerL();
    void ShowKeysInnerL();
    void BindKey(TInt aButton, TInt aScan);
    void ButtonKeysText(TInt aButton, TDes& aText) const;

    void UpdateRunState();
    void Blit();
    TInt64 NowUs() const;
    void ShowOsd(const TDesC& aText);
    void LoadRomL(const TDesC& aPath);
    void UnloadRom();
    void SaveBattery();
    void LoadBattery();
    void MakeSidePath(const TDesC& aExt, TFileName& aOut) const;
    void LoadSettings();
    void SaveSettings();
    void ApplyPalette();
    void ShowNoteL(const TDesC& aText, TBool aError);
    TBool ListDirL(const TDesC& aDir, CDesCArray& aShown, CDesCArray& aNames, RArray<TInt>& aKinds);

    static TInt StartupCallBack(TAny* aSelf);
    static gb_u32 TimeCallBack(void* aUser);

private:
    RFs iFs;
    gb_t* iGb;
    TUint8* iRom;
    TUint8* iCram;
    TUint16* iFb;
    TInt16* iAbuf;
    scaler_t* iScaler;
    CFbsBitmap* iBitmap;
    TInt iPixFormat;
    CFrameTimer* iTimer;
    CAudioOut* iAudio;
    CAsyncCallBack* iStartup;
    TS60GBSettings iSettings;
    TFileName iRomPath;

    TBool iMenuOpen;
    TBool iDialogOpen;
    TBool iUserPaused;
    TBool iBackground;
    TBool iRunning;
    TBool iTurbo;

    TInt iTickPeriodUs;
    TInt64 iNextFrameUs;
    TUint32 iFrameCount;
    TInt iFpsFrames;      /* frames drawn this second */
    TInt iEmuFrames;      /* frames emulated this second */
    TInt64 iFpsStart;
    TInt iFps;
    TInt iEmuFps;
    TUint32 iEmuTicks;    /* fast-counter ticks spent emulating */
    TUint32 iScaleTicks;  /* ... scaling into the bitmap */
    TUint32 iBlitTicks;   /* ... copying to the screen */
    TUint32 iUpdTicks;    /* ... LCD update */
    TInt iEmuUs;          /* averages per frame over the last second */
    TInt iScaleUs;
    TInt iBlitUs;
    TInt iUpdUs;
    TBool iBorderDirty;   /* bitmap borders need clearing */
    TBool iFullPresent;   /* next present must cover the whole screen */
    TBool iOverlayShown;
    CDirectScreenBitmap* iDsb;
    CDsbWaiter* iDsbWaiter;
    TBool iDsbActive;
    TBool iDsbFailed;     /* not supported: stay on plain direct drawing */
    TInt iDsbClear;       /* buffers whose borders still need clearing */
    TUint32 iDsbStart;
    TInt iDsbSkipped;
    TBool iDsbPending;    /* a frame waits for the display to be free */
    TBool iOvlInDsb;      /* overlay was drawn into the display buffers */
    CFbsBitmap* iOvlBmp;  /* overlay text, black = transparent */
    CFbsBitmapDevice* iOvlDev;
    CFbsBitGc* iOvlGc;
    TBuf<96> iOvlKey;     /* what iOvlBmp currently shows */
    TInt iFastFreq;
    CDirectScreenAccess* iDsa;
    TBool iDsaActive;
    TInt64 iLastHousekeeping;
    TBuf<64> iOsd;
    TInt64 iOsdUntil;
};

#endif
