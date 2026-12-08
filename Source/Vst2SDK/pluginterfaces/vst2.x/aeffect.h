/*
  ==============================================================================

   Fanfare - VST 2.4 host ABI (clean-room)

   This header declares the binary interface that every VST 2.x plug-in exposes
   (AEffect and the dispatcher / process / parameter function pointers) plus the
   string limit and flag constants the host needs.

   WHY THIS FILE EXISTS
   --------------------
   Fanfare hosts VST 2.x plug-ins through juce::VSTPluginFormat, which expects
   the interface header to be reachable as <pluginterfaces/vst2.x/aeffect.h>.
   Steinberg's own SDK headers may not be redistributed in this project, so this
   file re-declares the interface from its publicly documented layout. It is a
   compatibility declaration only: no Steinberg source, comments or text is
   reproduced here, and nothing in this file is copied from any VST SDK.

   The declarations are ABI-identical to what VST 2.x plug-ins are compiled
   against. Only the member order, sizes and numeric opcode values matter for
   interoperability; those are functional interface facts, not creative
   expression. Every constant below is the value that VST 2.4 defines
   (cross-checked against what shipping plug-ins actually expect).

   Layout rules that must be preserved exactly:
     - VstInt32 is always 32-bit; VstIntPtr is pointer-sized.
     - On Windows the plug-in calls use __cdecl (VSTCALLBACK).
     - Structures are 8-byte packed.

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#ifndef FANFARE_VST2_AEFFECT_H_INCLUDED
#define FANFARE_VST2_AEFFECT_H_INCLUDED

/* Note: juce_VSTPluginFormat includes this header *inside* `namespace Vst2`,
   so this file must stay self-contained: no #include, no extern "C" block, and
   nothing that depends on being at global scope. */

/* == Integral types ======================================================== */

typedef char VstInt8;
typedef short VstInt16;
typedef int VstInt32;
typedef long long VstInt64;

#if defined (_WIN64) || defined (__LP64__) || defined (_LP64) || defined (__aarch64__) || defined (_M_AMD64) || defined (_M_ARM64)
typedef VstInt64 VstIntPtr; /* 64-bit hosts: pointer-sized */
#else
typedef VstInt32 VstIntPtr;
#endif

/* == Calling convention ==================================================== */

#ifndef VSTCALLBACK
 #if defined (_WIN32) || defined (__WIN32__) || defined (WIN32)
  #define VSTCALLBACK __cdecl
 #else
  #define VSTCALLBACK
 #endif
#endif

#pragma pack(push, 8)

/* == Effect object ========================================================= */

struct AEffect;

typedef VstIntPtr (VSTCALLBACK* audioMasterCallback) (AEffect* effect, VstInt32 opcode, VstInt32 index,
                                                      VstIntPtr value, void* ptr, float opt);

typedef VstIntPtr (VSTCALLBACK* AEffectDispatcherProc) (AEffect* effect, VstInt32 opcode, VstInt32 index,
                                                        VstIntPtr value, void* ptr, float opt);

typedef void (VSTCALLBACK* AEffectProcessProc) (AEffect* effect, float** inputs, float** outputs,
                                                VstInt32 sampleFrames);

typedef void (VSTCALLBACK* AEffectProcessDoubleProc) (AEffect* effect, double** inputs, double** outputs,
                                                      VstInt32 sampleFrames);

typedef void (VSTCALLBACK* AEffectSetParameterProc) (AEffect* effect, VstInt32 index, float parameter);

typedef float (VSTCALLBACK* AEffectGetParameterProc) (AEffect* effect, VstInt32 index);

#ifndef kEffectMagic
 #define kEffectMagic ((VstInt32) 0x56737450) /* 'VstP' */
#endif

struct AEffect
{
    VstInt32 magic;                                 /* must be kEffectMagic ('VstP') */

    AEffectDispatcherProc dispatcher;
    AEffectProcessProc process;                     /* accumulating mode, deprecated in 2.4 */
    AEffectSetParameterProc setParameter;
    AEffectGetParameterProc getParameter;

    VstInt32 numPrograms;
    VstInt32 numParams;
    VstInt32 numInputs;
    VstInt32 numOutputs;

    VstInt32 flags;                                 /* see VstAEffectFlags */

    VstIntPtr resvd1;                               /* host owned, zeroed by the host */
    VstIntPtr resvd2;                               /* host owned, zeroed by the host */

    VstInt32 initialDelay;                          /* latency in samples */

    VstInt32 realQualities;                         /* deprecated */
    VstInt32 offQualities;                          /* deprecated */
    float    ioRatio;                               /* deprecated */

    void* object;                                   /* plug-in implementation pointer */
    void* user;                                     /* host usable slot */

    VstInt32 uniqueID;                              /* registered 4-char identifier */
    VstInt32 version;

    AEffectProcessProc processReplacing;            /* float32 replacing mode */

    AEffectProcessDoubleProc processDoubleReplacing;

    char future[56];                                /* reserved, must be zero */
};

/* == AEffect flags ========================================================= */

enum VstAEffectFlags
{
    effFlagsHasEditor          = 1 << 0,
    effFlagsCanReplacing       = 1 << 4,
    effFlagsProgramChunks      = 1 << 5,
    effFlagsIsSynth            = 1 << 8,
    effFlagsNoSoundInStop      = 1 << 9,
    effFlagsCanDoubleReplacing = 1 << 12,

    /* Deprecated in VST 2.4 but still part of the value space. */
    effFlagsHasClip            = 1 << 1,
    effFlagsHasVu              = 1 << 2,
    effFlagsCanMono            = 1 << 3,
    effFlagsExtIsAsync         = 1 << 10,
    effFlagsExtHasBuffer       = 1 << 11
};

/* == Dispatcher opcodes, host to plug-in (base set) ========================
   Values are the wire protocol: they must match the plug-in binary exactly.
   Deprecated entries still consume their slot so later values stay stable. */

enum AEffectOpcodes
{
    effOpen = 0,
    effClose = 1,

    effSetProgram = 2,
    effGetProgram = 3,
    effSetProgramName = 4,
    effGetProgramName = 5,

    effGetParamLabel = 6,
    effGetParamDisplay = 7,
    effGetParamName = 8,

    effGetVu = 9,

    effSetSampleRate = 10,
    effSetBlockSize = 11,
    effMainsChanged = 12,

    effEditGetRect = 13,
    effEditOpen = 14,
    effEditClose = 15,

    effEditDraw = 16,
    effEditMouse = 17,
    effEditKey = 18,

    effEditIdle = 19,

    effEditTop = 20,
    effEditSleep = 21,
    effIdentify = 22,

    effGetChunk = 23,
    effSetChunk = 24,

    effNumOpcodes = 25
};

/* == Host callback opcodes, plug-in to host (base set) ==================== */

enum AudioMasterOpcodes
{
    audioMasterAutomate = 0,
    audioMasterVersion = 1,
    audioMasterCurrentId = 2,
    audioMasterIdle = 3,
    audioMasterPinConnected = 4
};

/* == String limits ======================================================== */

enum VstStringConstants
{
    kVstMaxProgNameLen   = 24,
    kVstMaxParamStrLen   = 8,
    kVstMaxVendorStrLen  = 64,
    kVstMaxProductStrLen = 64,
    kVstMaxEffectNameLen = 32
};

#define kVstVersion 2400

/* == Rects ================================================================ */

typedef struct ERect
{
    VstInt16 top;
    VstInt16 left;
    VstInt16 bottom;
    VstInt16 right;
} ERect;

#pragma pack(pop)

#endif /* FANFARE_VST2_AEFFECT_H_INCLUDED */
