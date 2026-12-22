#ifndef S60GB_APP_H
#define S60GB_APP_H

#include <aknapp.h>
#include <akndoc.h>
#include <aknappui.h>

class CS60GBView;

const TUid KUidS60GB = { 0xE6B0E72A };

class CS60GBApplication : public CAknApplication
{
private:
    TUid AppDllUid() const;
    CApaDocument* CreateDocumentL();
};

class CS60GBDocument : public CAknDocument
{
public:
    CS60GBDocument(CEikApplication& aApp);
private:
    CEikAppUi* CreateAppUiL();
};

class CS60GBAppUi : public CAknAppUi
{
public:
    void ConstructL();
    ~CS60GBAppUi();

private:
    void HandleCommandL(TInt aCommand);
    void DynInitMenuPaneL(TInt aResourceId, CEikMenuPane* aMenuPane);
    void HandleForegroundEventL(TBool aForeground);
    void HandleResourceChangeL(TInt aType);
    void ProcessCommandL(TInt aCommand);

private:
    CS60GBView* iView;
};

#endif
