#include "s60gb_audio.h"

CAudioOut* CAudioOut::NewL(TInt aRate)
{
    CAudioOut* self = new (ELeave) CAudioOut(aRate);
    CleanupStack::PushL(self);
    self->ConstructL();
    CleanupStack::Pop(self);
    return self;
}

CAudioOut::CAudioOut(TInt aRate) : iRate(aRate), iVolume(2)
{
}

void CAudioOut::ConstructL()
{
    for (TInt i = 0; i < KBufCount; i++) {
        iBuf[i] = (TInt16*)User::AllocZL(KBufFrames * 4);
    }
    iStream = CMdaAudioOutputStream::NewL(*this);
}

CAudioOut::~CAudioOut()
{
    if (iStream) {
        iStream->Stop();
        delete iStream;
    }
    for (TInt i = 0; i < KBufCount; i++) User::Free(iBuf[i]);
}

static TInt RateEnum(TInt aRate)
{
    switch (aRate) {
    case 8000:  return TMdaAudioDataSettings::ESampleRate8000Hz;
    case 11025: return TMdaAudioDataSettings::ESampleRate11025Hz;
    case 16000: return TMdaAudioDataSettings::ESampleRate16000Hz;
    case 32000: return TMdaAudioDataSettings::ESampleRate32000Hz;
    case 44100: return TMdaAudioDataSettings::ESampleRate44100Hz;
    case 48000: return TMdaAudioDataSettings::ESampleRate48000Hz;
    default:    return TMdaAudioDataSettings::ESampleRate22050Hz;
    }
}

void CAudioOut::Open()
{
    if (iOpen || iOpening) return;
    iSettings.Query();
    iSettings.iSampleRate = RateEnum(iRate);
    iSettings.iChannels = TMdaAudioDataSettings::EChannelsStereo;
    iSettings.iFlags = TMdaAudioDataSettings::ENoNetworkRouting;
    iSettings.iVolume = 0;
    iOpening = ETrue;
    iStream->Open(&iSettings);
}

void CAudioOut::Start()
{
    iActive = ETrue;
    if (iVolume > 0) Open();
}

void CAudioOut::Stop()
{
    iActive = EFalse;
    if (iOpen || iOpening) {
        iStream->Stop();   /* MaoscPlayComplete(KErrCancel) follows */
    }
    iOpen = EFalse;
    iOpening = EFalse;
    iQueued = 0;
    iFill = 0;
}

void CAudioOut::SetVolume(TInt aLevel)
{
    iVolume = aLevel;
    if (aLevel <= 0) {
        if (iOpen || iOpening) {
            iStream->Stop();
            iOpen = iOpening = EFalse;
            iQueued = 0;
        }
        return;
    }
    if (iOpen) iStream->SetVolume(iStream->MaxVolume() * aLevel / 3);
    else if (iActive) Open();
}

void CAudioOut::MaoscOpenComplete(TInt aError)
{
    iOpening = EFalse;
    if (aError != KErrNone || !iActive) return;
    TRAPD(err, iStream->SetAudioPropertiesL(RateEnum(iRate), TMdaAudioDataSettings::EChannelsStereo));
    if (err != KErrNone) return;
    iStream->SetPriority(EMdaPriorityNormal, EMdaPriorityPreferenceTime);
    iStream->SetVolume(iStream->MaxVolume() * iVolume / 3);
    iOpen = ETrue;
    iQueued = 0;
}

void CAudioOut::MaoscBufferCopied(TInt /*aError*/, const TDesC8& /*aBuffer*/)
{
    if (iQueued > 0) iQueued--;
}

void CAudioOut::MaoscPlayComplete(TInt /*aError*/)
{
    /* underflow or stop: the stream must be reopened before writing */
    iOpen = EFalse;
    iOpening = EFalse;
    iQueued = 0;
}

void CAudioOut::Flush()
{
    if (iOpen && iQueued < KBufCount - 1) {
        iPtr[iCurrent].Set((const TUint8*)iBuf[iCurrent], KBufFrames * 4);
        TRAPD(err, iStream->WriteL(iPtr[iCurrent]));
        if (err == KErrNone) {
            iQueued++;
            iCurrent = (iCurrent + 1) % KBufCount;
        }
    }
    iFill = 0;
}

void CAudioOut::Push(const TInt16* aSamples, TInt aFrames)
{
    if (!iActive || iVolume <= 0) return;
    if (!iOpen) {
        Open();
        return;
    }
    while (aFrames > 0) {
        TInt n = KBufFrames - iFill;
        if (n > aFrames) n = aFrames;
        Mem::Copy(iBuf[iCurrent] + iFill * 2, aSamples, n * 4);
        iFill += n;
        aSamples += n * 2;
        aFrames -= n;
        if (iFill == KBufFrames) Flush();
    }
}
