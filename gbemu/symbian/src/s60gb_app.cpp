/*
 * s60gb_app.cpp - application, document and AppUi (menu commands,
 * focus handling). The real work happens in CS60GBView.
 */
#include <eikstart.h>
#include <eikmenup.h>
#include <eikbtgpc.h>
#include <eikspane.h>
#include <avkon.hrh>
#include <eikon.hrh>
#include <s60gb.rsg>

#include "s60gb.hrh"
#include "s60gb_app.h"
#include "s60gb_view.h"

/* ---- application / document ---- */

TUid CS60GBApplication::AppDllUid() const
{
    return KUidS60GB;
}

CApaDocument* CS60GBApplication::CreateDocumentL()
{
    return new (ELeave) CS60GBDocument(*this);
}

CS60GBDocument::CS60GBDocument(CEikApplication& aApp) : CAknDocument(aApp)
{
}

CEikAppUi* CS60GBDocument::CreateAppUiL()
{
    return new (ELeave) CS60GBAppUi;
}

/* ---- AppUi ---- */

void CS60GBAppUi::ConstructL()
{
    BaseConstructL(EAknEnableSkin);

    /* full screen: no status pane, softkey labels hidden while playing */
    if (StatusPane()) StatusPane()->MakeVisible(EFalse);
    if (Cba()) Cba()->MakeVisible(EFalse);

    iView = CS60GBView::NewL(ApplicationRect());
    iView->SetMopParent(this);
    AddToStackL(iView);
}

CS60GBAppUi::~CS60GBAppUi()
{
    if (iView) {
        RemoveFromStack(iView);
        delete iView;
    }
}

void CS60GBAppUi::HandleCommandL(TInt aCommand)
{
    switch (aCommand) {
    case EEikCmdExit:
    case EAknCmdExit:
    case EAknSoftkeyExit:
        if (iView) iView->Shutdown();
        Exit();
        break;
    case EAknSoftkeyBack:
        iView->TogglePause();
        break;
    case ECmdResume:
        iView->Resume();
        break;
    case ECmdLoadRom:
        iView->BrowseAndLoadL();
        break;
    case ECmdSaveState:
        iView->SaveStateL();
        break;
    case ECmdLoadState:
        iView->LoadStateL();
        break;
    case ECmdReset:
        iView->ResetL();
        break;
    case ECmdScaling:
    case ECmdSound:
    case ECmdFrameskip:
    case ECmdPalette:
    case ECmdSlot:
    case ECmdShowFps:
        iView->CycleSetting(aCommand);
        break;
    case ECmdSettings:
        iView->ShowSettingsL();
        break;
    case ECmdFastForward:
        iView->ToggleFastForward();
        iView->Resume();
        break;
    case ECmdKeys:
        iView->ShowKeysL();
        break;
    case ECmdHelp:
        iView->ShowHelpL();
        break;
    default:
        break;
    }
}

void CS60GBAppUi::DynInitMenuPaneL(TInt aResourceId, CEikMenuPane* aMenuPane)
{
    if (aResourceId == R_S60GB_MENU) {
        TBool rom = iView->RomLoaded();
        aMenuPane->SetItemDimmed(ECmdResume, !rom);
        aMenuPane->SetItemDimmed(ECmdSaveState, !rom);
        aMenuPane->SetItemDimmed(ECmdLoadState, !rom);
        aMenuPane->SetItemDimmed(ECmdReset, !rom);
        aMenuPane->SetItemDimmed(ECmdFastForward, !rom);
        aMenuPane->SetItemTextL(ECmdFastForward,
            iView->FastForward() ? _L("Fast forward: On") : _L("Fast forward: Off"));
    }
}

void CS60GBAppUi::HandleForegroundEventL(TBool aForeground)
{
    CAknAppUi::HandleForegroundEventL(aForeground);
    if (iView) iView->SetForeground(aForeground);
}

void CS60GBAppUi::HandleResourceChangeL(TInt aType)
{
    CAknAppUi::HandleResourceChangeL(aType);
    if (aType == KEikDynamicLayoutVariantSwitch && iView) {
        iView->SetExtentToWholeScreen();
    }
}

void CS60GBAppUi::ProcessCommandL(TInt aCommand)
{
    /* the Options softkey opens the menu: pause until it closes */
    if (aCommand == EAknSoftkeyOptions && iView) iView->SetMenuOpen(ETrue);
    CAknAppUi::ProcessCommandL(aCommand);
}

/* ---- entry point ---- */

LOCAL_C CApaApplication* NewApplication()
{
    return new CS60GBApplication;
}

GLDEF_C TInt E32Main()
{
    return EikStart::RunApplication(NewApplication);
}
