#ifndef S60GB_AUDIO_H
#define S60GB_AUDIO_H

#include <e32base.h>
#include <mdaaudiooutputstream.h>
#include <mda/common/audio.h>

/*
 * Streams 16-bit stereo PCM through CMdaAudioOutputStream.
 * The emulator pushes one frame of samples at a time; they are
 * collected into fixed-size chunks and queued to the device. When the
 * queue is full the newest chunk is dropped (keeps latency bounded),
 * and after an underflow the stream is reopened automatically.
 */
class CAudioOut : public CBase, public MMdaAudioOutputStreamCallback
{
public:
    static CAudioOut* NewL(TInt aRate);
    ~CAudioOut();

    void Start();
    void Stop();
    void SetVolume(TInt aLevel);          /* 0..3 */
    void Push(const TInt16* aSamples, TInt aFrames);

private:
    CAudioOut(TInt aRate);
    void ConstructL();
    void Open();
    void Flush();

    /* MMdaAudioOutputStreamCallback */
    void MaoscOpenComplete(TInt aError);
    void MaoscBufferCopied(TInt aError, const TDesC8& aBuffer);
    void MaoscPlayComplete(TInt aError);

private:
    enum { KBufCount = 4, KBufFrames = 1024 };
    CMdaAudioOutputStream* iStream;
    TMdaAudioDataSettings iSettings;
    TInt iRate;
    TInt16* iBuf[KBufCount];
    TPtrC8 iPtr[KBufCount];
    TInt iCurrent;        /* buffer being filled */
    TInt iFill;           /* frames in the current buffer */
    TInt iQueued;         /* buffers handed to the device */
    TInt iVolume;
    TBool iOpen;
    TBool iOpening;
    TBool iActive;        /* Start() called and not stopped */
};

#endif
