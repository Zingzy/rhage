#define _POSIX_C_SOURCE 200809L

#include "nvenc_loader.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Official NVIDIA Video Codec SDK v12.2 GUIDs (byte-verified against nvEncodeAPI.h). */
static const PulseGUID kNVEncCodecH264 = {
    0x6bc82762u, 0x4e63u, 0x4ca4u, {0xaa, 0x85, 0x1e, 0x50, 0xf3, 0x21, 0xf6, 0xbf}
};
static const PulseGUID kNVEncCodecHEVC = {
    0x790cdc88u, 0x4522u, 0x4d7bu, {0x94, 0x25, 0xbd, 0xa9, 0x97, 0x5f, 0x76, 0x03}
};
static const PulseGUID kNVEncH264ProfileHigh = {
    0xe7cbc309u, 0x4f7au, 0x4b89u, {0xaf, 0x2a, 0xd5, 0x37, 0xc9, 0x2b, 0xe3, 0x10}
};
static const PulseGUID kNVEncH264ProfileHigh444 = {
    0x7ac663cbu, 0xa598u, 0x4960u, {0xb8, 0x44, 0x33, 0x9b, 0x26, 0x1a, 0x7d, 0x52}
};
static const PulseGUID kNVEncHEVCProfileMain = {
    0xb514c39au, 0xb55bu, 0x40fau, {0x87, 0x8f, 0xf1, 0x25, 0x3b, 0x4d, 0xfd, 0xec}
};
static const PulseGUID kNVEncHEVCProfileFRExt = {
    0x51ec32b5u, 0x1b4cu, 0x453cu, {0x9c, 0xbd, 0xb6, 0x16, 0xbd, 0x62, 0x13, 0x41}
};
static const PulseGUID kNVEncPresetP1 = {
    0xfc0a8d3eu, 0x45f8u, 0x4cf8u, {0x80, 0xc7, 0x29, 0x88, 0x71, 0x59, 0x0e, 0xbf}
};

/* Minimal CUDA Driver API ABI for dlopen("libcuda.so.1"). */
typedef int CUresult;
typedef int CUdevice;
typedef void *CUcontext;
typedef uint64_t CUdeviceptr;
typedef void *CUexternalMemory;

#define PULSE_CUDA_SUCCESS 0
#define PULSE_CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD 1

typedef struct PulseCUDAExternalMemoryHandleDesc {
    uint32_t type;
    union {
        int fd;
        struct {
            void *handle;
            const void *name;
        } win32;
        const void *nvSciBufObject;
    } handle;
    uint64_t size;
    uint32_t flags;
    uint32_t reserved[16];
} PulseCUDAExternalMemoryHandleDesc;

typedef struct PulseCUDAExternalMemoryBufferDesc {
    uint64_t offset;
    uint64_t size;
    uint32_t flags;
    uint32_t reserved[16];
} PulseCUDAExternalMemoryBufferDesc;

typedef CUresult (*pfn_cuInit)(unsigned int flags);
typedef CUresult (*pfn_cuDeviceGet)(CUdevice *device, int ordinal);
typedef CUresult (*pfn_cuCtxCreate_v2)(CUcontext *pctx, unsigned int flags, CUdevice dev);
typedef CUresult (*pfn_cuCtxPushCurrent_v2)(CUcontext ctx);
typedef CUresult (*pfn_cuCtxPopCurrent_v2)(CUcontext *pctx);
typedef CUresult (*pfn_cuCtxDestroy_v2)(CUcontext ctx);
typedef CUresult (*pfn_cuImportExternalMemory)(
    CUexternalMemory *extMemOut,
    const PulseCUDAExternalMemoryHandleDesc *memHandleDesc
);
typedef CUresult (*pfn_cuExternalMemoryGetMappedBuffer)(
    CUdeviceptr *devPtr,
    CUexternalMemory extMem,
    const PulseCUDAExternalMemoryBufferDesc *bufferDesc
);
typedef CUresult (*pfn_cuMemFree_v2)(CUdeviceptr dptr);
typedef CUresult (*pfn_cuDestroyExternalMemory)(CUexternalMemory extMem);

/* Minimal NVENC v12.2 binary ABI structs matching NVIDIA nvEncodeAPI.h. */

typedef struct NV_ENC_QP {
    uint32_t qpInterP;
    uint32_t qpInterB;
    uint32_t qpIntra;
} NV_ENC_QP;

typedef struct NV_ENC_RC_PARAMS {
    uint32_t version;
    uint32_t rateControlMode;
    NV_ENC_QP constQP;
    uint32_t averageBitRate;
    uint32_t maxBitRate;
    uint32_t vbvBufferSize;
    uint32_t vbvInitialDelay;
    uint32_t enableMinQP : 1;
    uint32_t enableMaxQP : 1;
    uint32_t enableInitialRCQP : 1;
    uint32_t enableAQ : 1;
    uint32_t reservedBitField1 : 1;
    uint32_t enableLookahead : 1;
    uint32_t disableIadapt : 1;
    uint32_t disableBadapt : 1;
    uint32_t enableTemporalAQ : 1;
    uint32_t zeroReorderDelay : 1;
    uint32_t enableNonRefP : 1;
    uint32_t strictGOPTarget : 1;
    uint32_t aqStrength : 4;
    uint32_t reservedBitFields : 16;
    NV_ENC_QP minQP;
    NV_ENC_QP maxQP;
    NV_ENC_QP initialRCQP;
    uint32_t temporallayerIdxMask;
    uint8_t  temporalLayerQP[8];
    uint8_t  targetQuality;
    uint8_t  targetQualityLSB;
    uint16_t lookaheadDepth;
    uint8_t  lowDelayKeyFrameScale;
    uint8_t  yDcQPIndexOffset;
    uint8_t  uDcQPIndexOffset;
    uint8_t  vDcQPIndexOffset;
    uint32_t qpMapMode;
    uint32_t multiPass;
    uint32_t alphaLayerBitrateRatio;
    uint8_t  cbQPIndexOffset;
    uint8_t  crQPIndexOffset;
    uint16_t reserved2;
    uint32_t lookaheadLevel;
    uint32_t viewBitrateRatios[2];
    uint32_t reserved[4];
} NV_ENC_RC_PARAMS;

typedef struct NV_ENC_CONFIG_H264_VUI_PARAMETERS {
    uint32_t overscanInfoPresentFlag;
    uint32_t overscanInfo;
    uint32_t videoSignalTypePresentFlag;
    uint32_t videoFormat;
    uint32_t videoFullRangeFlag;
    uint32_t colourDescriptionPresentFlag;
    uint32_t colourPrimaries;
    uint32_t transferCharacteristics;
    uint32_t colourMatrix;
    uint32_t chromaSampleLocationFlag;
    uint32_t chromaSampleLocationTop;
    uint32_t chromaSampleLocationBot;
    uint32_t bitstreamRestrictionFlag;
    uint32_t timingInfoPresentFlag;
    uint32_t numUnitInTicks;
    uint32_t timeScale;
    uint32_t reserved[12];
} NV_ENC_CONFIG_H264_VUI_PARAMETERS;

typedef struct NV_ENC_CONFIG_H264 {
    uint32_t reserved : 1;
    uint32_t enableStereoMVC : 1;
    uint32_t hierarchicalPFrames : 1;
    uint32_t hierarchicalBFrames : 1;
    uint32_t outputBufferingPeriodSEI : 1;
    uint32_t outputPictureTimingSEI : 1;
    uint32_t outputAUD : 1;
    uint32_t disableSPSPPS : 1;
    uint32_t outputFramePackingSEI : 1;
    uint32_t outputRecoveryPointSEI : 1;
    uint32_t enableIntraRefresh : 1;
    uint32_t enableConstrainedEncoding : 1;
    uint32_t repeatSPSPPS : 1;
    uint32_t enableVFR : 1;
    uint32_t enableLTR : 1;
    uint32_t qpPrimeYZeroTransformBypassFlag : 1;
    uint32_t useConstrainedIntraPred : 1;
    uint32_t enableFillerDataInsertion : 1;
    uint32_t disableSVCPrefixNalu : 1;
    uint32_t enableScalabilityInfoSEI : 1;
    uint32_t singleSliceIntraRefresh : 1;
    uint32_t enableTimeCode : 1;
    uint32_t reservedBitFields : 10;
    uint32_t level;
    uint32_t idrPeriod;
    uint32_t separateColourPlaneFlag;
    uint32_t disableDeblockingFilterIDC;
    uint32_t numTemporalLayers;
    uint32_t spsId;
    uint32_t ppsId;
    uint32_t adaptiveTransformMode;
    uint32_t fmoMode;
    uint32_t bdirectMode;
    uint32_t entropyCodingMode;
    uint32_t stereoMode;
    uint32_t intraRefreshPeriod;
    uint32_t intraRefreshCnt;
    uint32_t maxNumRefFrames;
    uint32_t sliceMode;
    uint32_t sliceModeData;
    NV_ENC_CONFIG_H264_VUI_PARAMETERS h264VUIParameters;
    uint32_t ltrNumFrames;
    uint32_t ltrTrustMode;
    uint32_t chromaFormatIDC;
    uint32_t maxTemporalLayers;
    uint32_t useBFramesAsRef;
    uint32_t numRefL0;
    uint32_t numRefL1;
    uint32_t outputBitDepth;
    uint32_t inputBitDepth;
    uint32_t reserved1[265];
    void    *reserved2[64];
} NV_ENC_CONFIG_H264;

typedef struct NV_ENC_CONFIG_HEVC {
    uint32_t level;
    uint32_t tier;
    uint32_t minCUSize;
    uint32_t maxCUSize;
    uint32_t useConstrainedIntraPred : 1;
    uint32_t disableDeblockAcrossSliceBoundary : 1;
    uint32_t outputBufferingPeriodSEI : 1;
    uint32_t outputPictureTimingSEI : 1;
    uint32_t outputAUD : 1;
    uint32_t enableLTR : 1;
    uint32_t disableSPSPPS : 1;
    uint32_t repeatSPSPPS : 1;
    uint32_t enableIntraRefresh : 1;
    uint32_t chromaFormatIDC : 2;
    uint32_t pixelBitDepthMinus8 : 3;
    uint32_t enableFillerDataInsertion : 1;
    uint32_t enableConstrainedEncoding : 1;
    uint32_t enableAlphaLayerEncoding : 1;
    uint32_t singleSliceIntraRefresh : 1;
    uint32_t outputRecoveryPointSEI : 1;
    uint32_t outputTimeCodeSEI : 1;
    uint32_t reserved : 12;
    uint32_t idrPeriod;
    uint32_t intraRefreshPeriod;
    uint32_t intraRefreshCnt;
    uint32_t maxNumRefFramesInDPB;
    uint32_t ltrNumFrames;
    uint32_t vpsId;
    uint32_t spsId;
    uint32_t ppsId;
    uint32_t sliceMode;
    uint32_t sliceModeData;
    uint32_t maxTemporalLayersMinus1;
    NV_ENC_CONFIG_H264_VUI_PARAMETERS hevcVUIParameters;
    uint32_t ltrTrustMode;
    uint32_t useBFramesAsRef;
    uint32_t numRefL0;
    uint32_t numRefL1;
    uint32_t outputBitDepth;
    uint32_t inputBitDepth;
    uint32_t numViews;
    uint32_t reserved1[211];
    void    *reserved2[64];
} NV_ENC_CONFIG_HEVC;

typedef union NV_ENC_CODEC_CONFIG {
    NV_ENC_CONFIG_H264 h264Config;
    NV_ENC_CONFIG_HEVC hevcConfig;
    uint32_t           reserved[320];
} NV_ENC_CODEC_CONFIG;

typedef struct NV_ENC_CONFIG {
    uint32_t            version;
    PulseGUID           profileGUID;
    uint32_t            gopLength;
    int32_t             frameIntervalP;
    uint32_t            monoChromeEncoding;
    uint32_t            frameFieldMode;
    uint32_t            mvPrecision;
    NV_ENC_RC_PARAMS    rcParams;
    NV_ENC_CODEC_CONFIG encodeCodecConfig;
    uint32_t            reserved[278];
    void               *reserved2[64];
} NV_ENC_CONFIG;

typedef struct NV_ENC_PRESET_CONFIG {
    uint32_t      version;
    NV_ENC_CONFIG presetCfg;
    uint32_t      reserved1[255];
    void         *reserved2[64];
} NV_ENC_PRESET_CONFIG;

typedef struct NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS {
    uint32_t version;
    uint32_t deviceType;
    void    *device;
    void    *reserved;
    uint32_t apiVersion;
    uint32_t reserved1[253];
    void    *reserved2[64];
} NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS;

typedef struct NV_ENC_INITIALIZE_PARAMS {
    uint32_t       version;
    PulseGUID      encodeGUID;
    PulseGUID      presetGUID;
    uint32_t       encodeWidth;
    uint32_t       encodeHeight;
    uint32_t       darWidth;
    uint32_t       darHeight;
    uint32_t       frameRateNum;
    uint32_t       frameRateDen;
    uint32_t       enableEncodeAsync;
    uint32_t       enablePTD;
    uint32_t       reportSliceOffsets : 1;
    uint32_t       enableSubFrameWrite : 1;
    uint32_t       enableExternalMEHints : 1;
    uint32_t       enableMEOnlyMode : 1;
    uint32_t       enableWeightedPrediction : 1;
    uint32_t       splitEncodeMode : 4;
    uint32_t       enableOutputInVidmem : 1;
    uint32_t       enableReconFrameOutput : 1;
    uint32_t       enableOutputStats : 1;
    uint32_t       enableUniDirectionalB : 1;
    uint32_t       reservedBitFields : 19;
    uint32_t       privDataSize;
    uint32_t       reserved;
    void          *privData;
    NV_ENC_CONFIG *encodeConfig;
    uint32_t       maxEncodeWidth;
    uint32_t       maxEncodeHeight;
    uint32_t       maxMEHintCountsPerBlock[2];
    uint32_t       tuningInfo;
    uint32_t       bufferFormat;
    uint32_t       numStateBuffers;
    uint32_t       outputStatsLevel;
    uint32_t       reserved1[284];
    void          *reserved2[64];
} NV_ENC_INITIALIZE_PARAMS;

typedef struct NV_ENC_RECONFIGURE_PARAMS {
    uint32_t                 version;
    NV_ENC_INITIALIZE_PARAMS reInitEncodeParams;
    uint32_t                 resetEncoder : 1;
    uint32_t                 forceIDR : 1;
    uint32_t                 reserved : 30;
} NV_ENC_RECONFIGURE_PARAMS;

typedef struct NV_ENC_CREATE_INPUT_BUFFER {
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t memoryHeap;
    uint32_t bufferFmt;
    uint32_t reserved;
    void    *inputBuffer;
    void    *pSysMemBuffer;
    uint32_t reserved1[57];
    void    *reserved2[63];
} NV_ENC_CREATE_INPUT_BUFFER;

typedef struct NV_ENC_LOCK_INPUT_BUFFER {
    uint32_t version;
    uint32_t doNotWait : 1;
    uint32_t reservedBitFields : 31;
    void    *inputBuffer;
    void    *bufferDataPtr;
    uint32_t pitch;
    uint32_t reserved1[251];
    void    *reserved2[64];
} NV_ENC_LOCK_INPUT_BUFFER;

typedef struct NV_ENC_CREATE_BITSTREAM_BUFFER {
    uint32_t version;
    uint32_t size;
    uint32_t memoryHeap;
    uint32_t reserved;
    void    *bitstreamBuffer;
    void    *bitstreamBufferPtr;
    uint32_t reserved1[58];
    void    *reserved2[64];
} NV_ENC_CREATE_BITSTREAM_BUFFER;

typedef struct NV_ENC_REGISTER_RESOURCE {
    uint32_t version;
    uint32_t resourceType;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t subResourceIndex;
    void    *resourceToRegister;
    void    *registeredResource;
    uint32_t bufferFormat;
    uint32_t bufferUsage;
    void    *pInputFencePoint;
    uint32_t chromaOffset[2];
    uint32_t chromaOffsetIn[2];
    uint32_t reserved1[244];
    void    *reserved2[61];
} NV_ENC_REGISTER_RESOURCE;

typedef struct NV_ENC_MAP_INPUT_RESOURCE {
    uint32_t version;
    uint32_t subResourceIndex;
    void    *inputResource;
    void    *registeredResource;
    void    *mappedResource;
    uint32_t mappedBufferFmt;
    uint32_t reserved1[251];
    void    *reserved2[63];
} NV_ENC_MAP_INPUT_RESOURCE;

typedef struct NV_ENC_PIC_PARAMS {
    uint32_t version;
    uint32_t inputWidth;
    uint32_t inputHeight;
    uint32_t inputPitch;
    uint32_t encodePicFlags;
    uint32_t frameIdx;
    uint64_t inputTimeStamp;
    uint64_t inputDuration;
    void    *inputBuffer;
    void    *outputBitstream;
    void    *completionEvent;
    uint32_t bufferFmt;
    uint32_t pictureStruct;
    uint32_t pictureType;
    uint8_t  codecPicParams[1024];
    int8_t  *qpDeltaMap;
    uint32_t qpDeltaMapSize;
    uint32_t reservedBitFields;
    uint16_t meHintRefPicDist[2];
    uint32_t reserved1[286];
    void    *reserved2[60];
} NV_ENC_PIC_PARAMS;

typedef struct NV_ENC_LOCK_BITSTREAM {
    uint32_t version;
    uint32_t doNotWait : 1;
    uint32_t ltrFrame : 1;
    uint32_t getRCStats : 1;
    uint32_t reservedBitFields : 29;
    void    *outputBitstream;
    uint32_t *sliceOffsets;
    uint32_t frameIdx;
    uint32_t hwEncodeStatus;
    uint32_t numSlices;
    uint32_t bitstreamSizeInBytes;
    uint64_t outputTimeStamp;
    uint64_t outputDuration;
    void    *bitstreamBufferPtr;
    uint32_t pictureType;
    uint32_t pictureStruct;
    uint32_t frameAvgQP;
    uint32_t frameSatd;
    uint32_t ltrFrameIdx;
    uint32_t ltrFrameBitmap;
    uint32_t temporalId;
    uint32_t intraMBCount;
    uint32_t interMBCount;
    int32_t  averageMVX;
    int32_t  averageMVY;
    uint32_t reserved[218];
    void    *reserved2[64];
} NV_ENC_LOCK_BITSTREAM;

typedef PulseNVENCStatus (*PNVENCOPENENCODESESSION)(void *, uint32_t, void **);
typedef PulseNVENCStatus (*PNVENCGETENCODEGUIDCOUNT)(void *, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETENCODEPROFILEGUIDCOUNT)(void *, PulseGUID, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETENCODEPROFILEGUIDS)(void *, PulseGUID, PulseGUID *, uint32_t, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETENCODEGUIDS)(void *, PulseGUID *, uint32_t, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETINPUTFORMATCOUNT)(void *, PulseGUID, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETINPUTFORMATS)(void *, PulseGUID, uint32_t *, uint32_t, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETENCODECAPS)(void *, PulseGUID, void *, int *);
typedef PulseNVENCStatus (*PNVENCGETENCODEPRESETCOUNT)(void *, PulseGUID, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETENCODEPRESETGUIDS)(void *, PulseGUID, PulseGUID *, uint32_t, uint32_t *);
typedef PulseNVENCStatus (*PNVENCGETENCODEPRESETCONFIG)(void *, PulseGUID, PulseGUID, NV_ENC_PRESET_CONFIG *);
typedef PulseNVENCStatus (*PNVENCINITIALIZEENCODER)(void *, NV_ENC_INITIALIZE_PARAMS *);
typedef PulseNVENCStatus (*PNVENCCREATEINPUTBUFFER)(void *, NV_ENC_CREATE_INPUT_BUFFER *);
typedef PulseNVENCStatus (*PNVENCDESTROYINPUTBUFFER)(void *, void *);
typedef PulseNVENCStatus (*PNVENCCREATEBITSTREAMBUFFER)(void *, NV_ENC_CREATE_BITSTREAM_BUFFER *);
typedef PulseNVENCStatus (*PNVENCDESTROYBITSTREAMBUFFER)(void *, void *);
typedef PulseNVENCStatus (*PNVENCENCODEPICTURE)(void *, NV_ENC_PIC_PARAMS *);
typedef PulseNVENCStatus (*PNVENCLOCKBITSTREAM)(void *, NV_ENC_LOCK_BITSTREAM *);
typedef PulseNVENCStatus (*PNVENCUNLOCKBITSTREAM)(void *, void *);
typedef PulseNVENCStatus (*PNVENCLOCKINPUTBUFFER)(void *, NV_ENC_LOCK_INPUT_BUFFER *);
typedef PulseNVENCStatus (*PNVENCUNLOCKINPUTBUFFER)(void *, void *);
typedef PulseNVENCStatus (*PNVENCGETENCODESTATS)(void *, void *);
typedef PulseNVENCStatus (*PNVENCGETSEQUENCEPARAMS)(void *, void *);
typedef PulseNVENCStatus (*PNVENCREGISTERASYNCEVENT)(void *, void *);
typedef PulseNVENCStatus (*PNVENCUNREGISTERASYNCEVENT)(void *, void *);
typedef PulseNVENCStatus (*PNVENCMAPINPUTRESOURCE)(void *, NV_ENC_MAP_INPUT_RESOURCE *);
typedef PulseNVENCStatus (*PNVENCUNMAPINPUTRESOURCE)(void *, void *);
typedef PulseNVENCStatus (*PNVENCDESTROYENCODER)(void *);
typedef PulseNVENCStatus (*PNVENCINVALIDATEREFFRAMES)(void *, uint64_t);
typedef PulseNVENCStatus (*PNVENCOPENENCODESESSIONEX)(NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS *, void **);
typedef PulseNVENCStatus (*PNVENCREGISTERRESOURCE)(void *, NV_ENC_REGISTER_RESOURCE *);
typedef PulseNVENCStatus (*PNVENCUNREGISTERRESOURCE)(void *, void *);
typedef PulseNVENCStatus (*PNVENCRECONFIGUREENCODER)(void *, NV_ENC_RECONFIGURE_PARAMS *);
typedef const char *(*PNVENCGETLASTERRORSTRING)(void *);
typedef PulseNVENCStatus (*PNVENCGETENCODEPRESETCONFIGEX)(
    void *, PulseGUID, PulseGUID, uint32_t, NV_ENC_PRESET_CONFIG *
);

typedef struct NV_ENCODE_API_FUNCTION_LIST {
    uint32_t                         version;
    uint32_t                         reserved;
    PNVENCOPENENCODESESSION          nvEncOpenEncodeSession;
    PNVENCGETENCODEGUIDCOUNT         nvEncGetEncodeGUIDCount;
    PNVENCGETENCODEPROFILEGUIDCOUNT  nvEncGetEncodeProfileGUIDCount;
    PNVENCGETENCODEPROFILEGUIDS      nvEncGetEncodeProfileGUIDs;
    PNVENCGETENCODEGUIDS             nvEncGetEncodeGUIDs;
    PNVENCGETINPUTFORMATCOUNT        nvEncGetInputFormatCount;
    PNVENCGETINPUTFORMATS            nvEncGetInputFormats;
    PNVENCGETENCODECAPS              nvEncGetEncodeCaps;
    PNVENCGETENCODEPRESETCOUNT       nvEncGetEncodePresetCount;
    PNVENCGETENCODEPRESETGUIDS       nvEncGetEncodePresetGUIDs;
    PNVENCGETENCODEPRESETCONFIG      nvEncGetEncodePresetConfig;
    PNVENCINITIALIZEENCODER          nvEncInitializeEncoder;
    PNVENCCREATEINPUTBUFFER          nvEncCreateInputBuffer;
    PNVENCDESTROYINPUTBUFFER         nvEncDestroyInputBuffer;
    PNVENCCREATEBITSTREAMBUFFER      nvEncCreateBitstreamBuffer;
    PNVENCDESTROYBITSTREAMBUFFER     nvEncDestroyBitstreamBuffer;
    PNVENCENCODEPICTURE              nvEncEncodePicture;
    PNVENCLOCKBITSTREAM              nvEncLockBitstream;
    PNVENCUNLOCKBITSTREAM            nvEncUnlockBitstream;
    PNVENCLOCKINPUTBUFFER            nvEncLockInputBuffer;
    PNVENCUNLOCKINPUTBUFFER          nvEncUnlockInputBuffer;
    PNVENCGETENCODESTATS             nvEncGetEncodeStats;
    PNVENCGETSEQUENCEPARAMS          nvEncGetSequenceParams;
    PNVENCREGISTERASYNCEVENT         nvEncRegisterAsyncEvent;
    PNVENCUNREGISTERASYNCEVENT       nvEncUnregisterAsyncEvent;
    PNVENCMAPINPUTRESOURCE           nvEncMapInputResource;
    PNVENCUNMAPINPUTRESOURCE         nvEncUnmapInputResource;
    PNVENCDESTROYENCODER             nvEncDestroyEncoder;
    PNVENCINVALIDATEREFFRAMES        nvEncInvalidateRefFrames;
    PNVENCOPENENCODESESSIONEX        nvEncOpenEncodeSessionEx;
    PNVENCREGISTERRESOURCE           nvEncRegisterResource;
    PNVENCUNREGISTERRESOURCE         nvEncUnregisterResource;
    PNVENCRECONFIGUREENCODER         nvEncReconfigureEncoder;
    void                            *reserved1;
    void                            *nvEncCreateMVBuffer;
    void                            *nvEncDestroyMVBuffer;
    void                            *nvEncRunMotionEstimationOnly;
    PNVENCGETLASTERRORSTRING         nvEncGetLastErrorString;
    void                            *nvEncSetIOCudaStreams;
    PNVENCGETENCODEPRESETCONFIGEX    nvEncGetEncodePresetConfigEx;
    void                            *nvEncGetSequenceParamEx;
    void                            *nvEncRestoreEncoderState;
    void                            *reserved2[278];
} NV_ENCODE_API_FUNCTION_LIST;

typedef PulseNVENCStatus (*pfn_NvEncodeAPICreateInstance)(NV_ENCODE_API_FUNCTION_LIST *);
typedef PulseNVENCStatus (*pfn_NvEncodeAPIGetMaxSupportedVersion)(uint32_t *);

struct PulseNVENCEncoder {
    void *lib_nvenc;
    void *lib_cuda;

    pfn_cuInit                          cuInit;
    pfn_cuDeviceGet                     cuDeviceGet;
    pfn_cuCtxCreate_v2                  cuCtxCreate;
    pfn_cuCtxPushCurrent_v2             cuCtxPushCurrent;
    pfn_cuCtxPopCurrent_v2              cuCtxPopCurrent;
    pfn_cuCtxDestroy_v2                 cuCtxDestroy;
    pfn_cuImportExternalMemory          cuImportExternalMemory;
    pfn_cuExternalMemoryGetMappedBuffer cuExternalMemoryGetMappedBuffer;
    pfn_cuMemFree_v2                    cuMemFree;
    pfn_cuDestroyExternalMemory         cuDestroyExternalMemory;

    CUcontext                   cuda_ctx;
    NV_ENCODE_API_FUNCTION_LIST fn;
    void                       *session;
    void                       *input_buf;
    void                       *bitstream_buf;

    PulseNVENCConfig         cfg;
    NV_ENC_CONFIG            enc_cfg;
    NV_ENC_INITIALIZE_PARAMS init_params;
    uint32_t                 frame_idx;
    uint8_t                 *out_scratch;
    size_t                   out_scratch_cap;
};

static void set_err(char *buf, size_t cap, const char *msg) {
    if (buf && cap > 0) {
        snprintf(buf, cap, "%s", msg ? msg : "unknown error");
    }
}

static uint64_t monotonic_us(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000);
}

static int load_symbol(void *lib, const char *name, void *fn_out) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return 0;
    }
    memcpy(fn_out, &sym, sizeof(void *));
    return 1;
}

int pulse_nvenc_probe(uint32_t *out_max_version, char *err_buf, size_t err_cap) {
    void *lib = dlopen("libnvidia-encode.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        set_err(err_buf, err_cap, dlerror());
        return 0;
    }
    pfn_NvEncodeAPICreateInstance create_fn = NULL;
    pfn_NvEncodeAPIGetMaxSupportedVersion ver_fn = NULL;
    if (!load_symbol(lib, "NvEncodeAPICreateInstance", &create_fn)) {
        set_err(err_buf, err_cap, "missing NvEncodeAPICreateInstance symbol");
        dlclose(lib);
        return 0;
    }
    if (load_symbol(lib, "NvEncodeAPIGetMaxSupportedVersion", &ver_fn) && out_max_version) {
        uint32_t max_ver = 0;
        if (ver_fn(&max_ver) == PULSE_NV_ENC_SUCCESS) {
            *out_max_version = max_ver;
        }
    }
    dlclose(lib);
    return 1;
}

static int ensure_out_scratch(PulseNVENCEncoder *enc, size_t needed) {
    if (needed <= enc->out_scratch_cap) {
        return 1;
    }
    size_t new_cap = needed + 4096u;
    uint8_t *p = (uint8_t *)realloc(enc->out_scratch, new_cap);
    if (!p) {
        return 0;
    }
    enc->out_scratch = p;
    enc->out_scratch_cap = new_cap;
    return 1;
}

PulseNVENCEncoder *pulse_nvenc_create(const PulseNVENCConfig *cfg, char *err_buf, size_t err_cap) {
    if (!cfg || cfg->width == 0 || cfg->height == 0 || cfg->fps == 0) {
        set_err(err_buf, err_cap, "invalid NVENC config dimensions or fps");
        return NULL;
    }

    PulseNVENCEncoder *enc = (PulseNVENCEncoder *)calloc(1, sizeof(PulseNVENCEncoder));
    if (!enc) {
        set_err(err_buf, err_cap, "calloc PulseNVENCEncoder failed");
        return NULL;
    }
    enc->cfg = *cfg;

    enc->lib_cuda = dlopen("libcuda.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!enc->lib_cuda) {
        set_err(err_buf, err_cap, dlerror());
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    if (!load_symbol(enc->lib_cuda, "cuInit", &enc->cuInit) ||
        !load_symbol(enc->lib_cuda, "cuDeviceGet", &enc->cuDeviceGet) ||
        !load_symbol(enc->lib_cuda, "cuCtxCreate_v2", &enc->cuCtxCreate) ||
        !load_symbol(enc->lib_cuda, "cuCtxPushCurrent_v2", &enc->cuCtxPushCurrent) ||
        !load_symbol(enc->lib_cuda, "cuCtxPopCurrent_v2", &enc->cuCtxPopCurrent) ||
        !load_symbol(enc->lib_cuda, "cuCtxDestroy_v2", &enc->cuCtxDestroy)) {
        set_err(err_buf, err_cap, "missing core CUDA driver symbols");
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    /* Optional zero-copy DMA-BUF external memory hooks (CUDA 10.0+). */
    (void)load_symbol(enc->lib_cuda, "cuImportExternalMemory", &enc->cuImportExternalMemory);
    (void)load_symbol(enc->lib_cuda, "cuExternalMemoryGetMappedBuffer", &enc->cuExternalMemoryGetMappedBuffer);
    (void)load_symbol(enc->lib_cuda, "cuMemFree_v2", &enc->cuMemFree);
    (void)load_symbol(enc->lib_cuda, "cuDestroyExternalMemory", &enc->cuDestroyExternalMemory);

    if (enc->cuInit(0) != PULSE_CUDA_SUCCESS) {
        set_err(err_buf, err_cap, "cuInit failed");
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    CUdevice dev = 0;
    if (enc->cuDeviceGet(&dev, (int)cfg->cuda_device_index) != PULSE_CUDA_SUCCESS) {
        set_err(err_buf, err_cap, "cuDeviceGet failed");
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    if (enc->cuCtxCreate(&enc->cuda_ctx, 0, dev) != PULSE_CUDA_SUCCESS) {
        set_err(err_buf, err_cap, "cuCtxCreate_v2 failed");
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    {
        CUcontext popped_ctx = NULL;
        (void)enc->cuCtxPopCurrent(&popped_ctx);
    }

    enc->lib_nvenc = dlopen("libnvidia-encode.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!enc->lib_nvenc) {
        set_err(err_buf, err_cap, dlerror());
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    pfn_NvEncodeAPICreateInstance create_inst = NULL;
    if (!load_symbol(enc->lib_nvenc, "NvEncodeAPICreateInstance", &create_inst)) {
        set_err(err_buf, err_cap, "missing NvEncodeAPICreateInstance");
        pulse_nvenc_destroy(enc);
        return NULL;
    }

    enc->fn.version = PULSE_NVENC_STRUCT_VERSION(2);
    PulseNVENCStatus st = create_inst(&enc->fn);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "NvEncodeAPICreateInstance failed (status=%d)", (int)st);
        pulse_nvenc_destroy(enc);
        return NULL;
    }

    NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS open_params;
    memset(&open_params, 0, sizeof(open_params));
    open_params.version = PULSE_NVENC_STRUCT_VERSION(1);
    open_params.deviceType = PULSE_NV_ENC_DEVICE_TYPE_CUDA;
    open_params.device = enc->cuda_ctx;
    open_params.apiVersion = PULSE_NVENC_API_VERSION;

    st = enc->fn.nvEncOpenEncodeSessionEx(&open_params, &enc->session);
    if (st != PULSE_NV_ENC_SUCCESS || !enc->session) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncOpenEncodeSessionEx failed (status=%d)", (int)st);
        pulse_nvenc_destroy(enc);
        return NULL;
    }

    PulseGUID codec_guid = (cfg->codec == PULSE_NVENC_CODEC_HEVC) ? kNVEncCodecHEVC : kNVEncCodecH264;
    PulseGUID profile_guid;
    if (cfg->codec == PULSE_NVENC_CODEC_HEVC) {
        profile_guid = cfg->is_444 ? kNVEncHEVCProfileFRExt : kNVEncHEVCProfileMain;
    } else {
        profile_guid = cfg->is_444 ? kNVEncH264ProfileHigh444 : kNVEncH264ProfileHigh;
    }

    NV_ENC_PRESET_CONFIG preset_cfg;
    memset(&preset_cfg, 0, sizeof(preset_cfg));
    preset_cfg.version = PULSE_NVENC_STRUCT_VERSION(4);
    preset_cfg.presetCfg.version = PULSE_NVENC_STRUCT_VERSION(7);

    if (enc->fn.nvEncGetEncodePresetConfigEx) {
        st = enc->fn.nvEncGetEncodePresetConfigEx(
            enc->session,
            codec_guid,
            kNVEncPresetP1,
            PULSE_NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY,
            &preset_cfg
        );
    } else {
        st = enc->fn.nvEncGetEncodePresetConfig(enc->session, codec_guid, kNVEncPresetP1, &preset_cfg);
    }
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncGetEncodePresetConfigEx(P1, ULL) failed (status=%d)", (int)st);
        pulse_nvenc_destroy(enc);
        return NULL;
    }

    enc->enc_cfg = preset_cfg.presetCfg;
    enc->enc_cfg.version = PULSE_NVENC_STRUCT_VERSION(7);
    enc->enc_cfg.profileGUID = profile_guid;
    enc->enc_cfg.gopLength = PULSE_NVENC_INFINITE_GOPLENGTH;
    enc->enc_cfg.frameIntervalP = 1; /* Zero B-frames (IPPP...). */

    uint32_t avg_bps = cfg->bitrate_kbps * 1000u;
    uint32_t max_bps = (cfg->max_bitrate_kbps >= cfg->bitrate_kbps ? cfg->max_bitrate_kbps : cfg->bitrate_kbps) * 1000u;
    uint32_t vbv_bits = avg_bps / cfg->fps;
    if (vbv_bits < 16384u) {
        vbv_bits = 16384u;
    }

    enc->enc_cfg.rcParams.rateControlMode = PULSE_NV_ENC_PARAMS_RC_CBR;
    enc->enc_cfg.rcParams.averageBitRate = avg_bps;
    enc->enc_cfg.rcParams.maxBitRate = max_bps;
    enc->enc_cfg.rcParams.vbvBufferSize = vbv_bits;
    enc->enc_cfg.rcParams.vbvInitialDelay = vbv_bits;
    enc->enc_cfg.rcParams.zeroReorderDelay = 1;
    enc->enc_cfg.rcParams.lowDelayKeyFrameScale = 1;
    enc->enc_cfg.rcParams.enableLookahead = 0;

    uint32_t ir_period = cfg->intra_refresh_period > 0 ? cfg->intra_refresh_period : (cfg->fps * 2u);
    uint32_t ir_cnt = cfg->intra_refresh_count > 0 ? cfg->intra_refresh_count : 15u;

    if (cfg->codec == PULSE_NVENC_CODEC_HEVC) {
        NV_ENC_CONFIG_HEVC *hevc = &enc->enc_cfg.encodeCodecConfig.hevcConfig;
        hevc->chromaFormatIDC = cfg->is_444 ? 3u : 1u;
        hevc->pixelBitDepthMinus8 = 0u;
        hevc->repeatSPSPPS = 1u;
        hevc->disableSPSPPS = 0u;
        hevc->enableIntraRefresh = 1u;
        hevc->intraRefreshPeriod = ir_period;
        hevc->intraRefreshCnt = ir_cnt;
        hevc->idrPeriod = PULSE_NVENC_INFINITE_GOPLENGTH;
        hevc->maxNumRefFramesInDPB = 1u;
    } else {
        NV_ENC_CONFIG_H264 *h264 = &enc->enc_cfg.encodeCodecConfig.h264Config;
        h264->chromaFormatIDC = cfg->is_444 ? 3u : 1u;
        h264->separateColourPlaneFlag = 0u;
        h264->repeatSPSPPS = 1u;
        h264->disableSPSPPS = 0u;
        h264->enableIntraRefresh = 1u;
        h264->intraRefreshPeriod = ir_period;
        h264->intraRefreshCnt = ir_cnt;
        h264->idrPeriod = PULSE_NVENC_INFINITE_GOPLENGTH;
        h264->maxNumRefFrames = 1u;
    }

    memset(&enc->init_params, 0, sizeof(enc->init_params));
    enc->init_params.version = PULSE_NVENC_STRUCT_VERSION(6);
    enc->init_params.encodeGUID = codec_guid;
    enc->init_params.presetGUID = kNVEncPresetP1;
    enc->init_params.encodeWidth = cfg->width;
    enc->init_params.encodeHeight = cfg->height;
    enc->init_params.darWidth = cfg->width;
    enc->init_params.darHeight = cfg->height;
    enc->init_params.frameRateNum = cfg->fps;
    enc->init_params.frameRateDen = 1u;
    enc->init_params.enableEncodeAsync = 0u;
    enc->init_params.enablePTD = 1u;
    enc->init_params.tuningInfo = PULSE_NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
    enc->init_params.bufferFormat = cfg->buffer_format != 0
        ? cfg->buffer_format
        : (cfg->is_444 ? PULSE_NV_ENC_BUFFER_FORMAT_ARGB : PULSE_NV_ENC_BUFFER_FORMAT_NV12);
    enc->init_params.maxEncodeWidth = cfg->width;
    enc->init_params.maxEncodeHeight = cfg->height;
    enc->init_params.encodeConfig = &enc->enc_cfg;

    st = enc->fn.nvEncInitializeEncoder(enc->session, &enc->init_params);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncInitializeEncoder failed (status=%d)", (int)st);
        pulse_nvenc_destroy(enc);
        return NULL;
    }

    NV_ENC_CREATE_INPUT_BUFFER in_req;
    memset(&in_req, 0, sizeof(in_req));
    in_req.version = PULSE_NVENC_STRUCT_VERSION(1);
    in_req.width = cfg->width;
    in_req.height = cfg->height;
    in_req.bufferFmt = enc->init_params.bufferFormat;

    st = enc->fn.nvEncCreateInputBuffer(enc->session, &in_req);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncCreateInputBuffer failed (status=%d)", (int)st);
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    enc->input_buf = in_req.inputBuffer;

    NV_ENC_CREATE_BITSTREAM_BUFFER bs_req;
    memset(&bs_req, 0, sizeof(bs_req));
    bs_req.version = PULSE_NVENC_STRUCT_VERSION(1);
    st = enc->fn.nvEncCreateBitstreamBuffer(enc->session, &bs_req);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncCreateBitstreamBuffer failed (status=%d)", (int)st);
        pulse_nvenc_destroy(enc);
        return NULL;
    }
    enc->bitstream_buf = bs_req.bitstreamBuffer;
    return enc;
}

static int encode_and_extract_bitstream(
    PulseNVENCEncoder *enc,
    void *input_surface,
    uint32_t width,
    uint32_t height,
    uint32_t pitch,
    uint32_t buffer_format,
    uint64_t pts_us,
    int force_idr,
    PulseNVENCEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    uint64_t t0 = monotonic_us();

    NV_ENC_PIC_PARAMS pic;
    memset(&pic, 0, sizeof(pic));
    pic.version = PULSE_NVENC_STRUCT_VERSION(4);
    pic.inputWidth = width;
    pic.inputHeight = height;
    pic.inputPitch = pitch;
    pic.inputBuffer = input_surface;
    pic.outputBitstream = enc->bitstream_buf;
    pic.bufferFmt = buffer_format;
    pic.pictureStruct = PULSE_NV_ENC_PIC_STRUCT_FRAME;
    pic.frameIdx = enc->frame_idx++;
    pic.inputTimeStamp = pts_us;
    if (force_idr) {
        pic.encodePicFlags = PULSE_NV_ENC_PIC_FLAG_FORCEIDR | PULSE_NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;
    }

    PulseNVENCStatus st = enc->fn.nvEncEncodePicture(enc->session, &pic);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncEncodePicture failed (status=%d)", (int)st);
        return -1;
    }

    NV_ENC_LOCK_BITSTREAM lock_bs;
    memset(&lock_bs, 0, sizeof(lock_bs));
    lock_bs.version = PULSE_NVENC_STRUCT_VERSION(2);
    lock_bs.outputBitstream = enc->bitstream_buf;

    st = enc->fn.nvEncLockBitstream(enc->session, &lock_bs);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncLockBitstream failed (status=%d)", (int)st);
        return -1;
    }

    if (!ensure_out_scratch(enc, lock_bs.bitstreamSizeInBytes)) {
        (void)enc->fn.nvEncUnlockBitstream(enc->session, enc->bitstream_buf);
        set_err(err_buf, err_cap, "out of memory allocating Annex-B output buffer");
        return -1;
    }
    if (lock_bs.bitstreamSizeInBytes > 0 && lock_bs.bitstreamBufferPtr) {
        memcpy(enc->out_scratch, lock_bs.bitstreamBufferPtr, lock_bs.bitstreamSizeInBytes);
    }

    uint32_t pic_type = lock_bs.pictureType;
    uint32_t out_size = lock_bs.bitstreamSizeInBytes;
    (void)enc->fn.nvEncUnlockBitstream(enc->session, enc->bitstream_buf);

    uint64_t t1 = monotonic_us();
    out->data = enc->out_scratch;
    out->size = out_size;
    out->is_keyframe = (pic_type == PULSE_NV_ENC_PIC_TYPE_IDR || pic_type == PULSE_NV_ENC_PIC_TYPE_I) ? 1u : 0u;
    out->encode_us = (t1 >= t0) ? (uint32_t)(t1 - t0) : 0u;
    out->pts_us = pts_us;
    return 0;
}

static void copy_plane_2d(
    uint8_t *dst,
    uint32_t dst_pitch,
    const uint8_t *src,
    uint32_t src_pitch,
    uint32_t row_bytes,
    uint32_t rows
) {
    for (uint32_t y = 0; y < rows; ++y) {
        memcpy(dst + (size_t)y * dst_pitch, src + (size_t)y * src_pitch, row_bytes);
    }
}

int pulse_nvenc_encode_host(
    PulseNVENCEncoder *enc,
    const uint8_t *plane0,
    uint32_t stride0,
    const uint8_t *plane1,
    uint32_t stride1,
    const uint8_t *plane2,
    uint32_t stride2,
    uint32_t buffer_format,
    uint64_t pts_us,
    int force_idr,
    PulseNVENCEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    if (!enc || !enc->session || !plane0 || !out) {
        set_err(err_buf, err_cap, "invalid arguments to pulse_nvenc_encode_host");
        return -1;
    }

    NV_ENC_LOCK_INPUT_BUFFER lock_in;
    memset(&lock_in, 0, sizeof(lock_in));
    lock_in.version = PULSE_NVENC_STRUCT_VERSION(1);
    lock_in.inputBuffer = enc->input_buf;

    PulseNVENCStatus st = enc->fn.nvEncLockInputBuffer(enc->session, &lock_in);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncLockInputBuffer failed (status=%d)", (int)st);
        return -1;
    }

    uint8_t *dst = (uint8_t *)lock_in.bufferDataPtr;
    uint32_t w = enc->cfg.width;
    uint32_t h = enc->cfg.height;
    uint32_t fmt = buffer_format != 0 ? buffer_format : enc->init_params.bufferFormat;

    if (fmt == PULSE_NV_ENC_BUFFER_FORMAT_ARGB || fmt == PULSE_NV_ENC_BUFFER_FORMAT_ABGR) {
        uint32_t row_bytes = w * 4u;
        copy_plane_2d(dst, lock_in.pitch, plane0, stride0 ? stride0 : row_bytes, row_bytes, h);
    } else if (fmt == PULSE_NV_ENC_BUFFER_FORMAT_NV12) {
        copy_plane_2d(dst, lock_in.pitch, plane0, stride0 ? stride0 : w, w, h);
        if (plane1) {
            copy_plane_2d(
                dst + (size_t)lock_in.pitch * h,
                lock_in.pitch,
                plane1,
                stride1 ? stride1 : w,
                w,
                (h + 1u) / 2u
            );
        }
    } else if (fmt == PULSE_NV_ENC_BUFFER_FORMAT_YUV444) {
        size_t plane_bytes = (size_t)lock_in.pitch * h;
        copy_plane_2d(dst, lock_in.pitch, plane0, stride0 ? stride0 : w, w, h);
        if (plane1) {
            copy_plane_2d(dst + plane_bytes, lock_in.pitch, plane1, stride1 ? stride1 : w, w, h);
        }
        if (plane2) {
            copy_plane_2d(dst + plane_bytes * 2u, lock_in.pitch, plane2, stride2 ? stride2 : w, w, h);
        }
    }

    (void)enc->fn.nvEncUnlockInputBuffer(enc->session, enc->input_buf);
    return encode_and_extract_bitstream(
        enc,
        enc->input_buf,
        w,
        h,
        lock_in.pitch,
        fmt,
        pts_us,
        force_idr,
        out,
        err_buf,
        err_cap
    );
}

int pulse_nvenc_encode_dmabuf(
    PulseNVENCEncoder *enc,
    int dmabuf_fd,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    uint32_t size_bytes,
    uint32_t buffer_format,
    uint64_t pts_us,
    int force_idr,
    PulseNVENCEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    if (!enc || !enc->session || dmabuf_fd < 0 || !out) {
        set_err(err_buf, err_cap, "invalid arguments to pulse_nvenc_encode_dmabuf");
        return -1;
    }
    if (!enc->cuImportExternalMemory || !enc->cuExternalMemoryGetMappedBuffer ||
        !enc->cuMemFree || !enc->cuDestroyExternalMemory) {
        set_err(err_buf, err_cap, "CUDA external memory DMA-BUF import symbols unavailable");
        return -1;
    }

    int dup_fd = dup(dmabuf_fd);
    if (dup_fd < 0) {
        set_err(err_buf, err_cap, "dup(dmabuf_fd) failed");
        return -1;
    }

    CUcontext prev_ctx = NULL;
    (void)enc->cuCtxPushCurrent(enc->cuda_ctx);

    PulseCUDAExternalMemoryHandleDesc hdesc;
    memset(&hdesc, 0, sizeof(hdesc));
    hdesc.type = PULSE_CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD;
    hdesc.handle.fd = dup_fd;
    hdesc.size = size_bytes > 0 ? (uint64_t)size_bytes : (uint64_t)stride * (uint64_t)height;

    CUexternalMemory ext_mem = NULL;
    if (enc->cuImportExternalMemory(&ext_mem, &hdesc) != PULSE_CUDA_SUCCESS) {
        close(dup_fd);
        (void)enc->cuCtxPopCurrent(&prev_ctx);
        set_err(err_buf, err_cap, "cuImportExternalMemory(dmabuf_fd) failed");
        return -1;
    }

    PulseCUDAExternalMemoryBufferDesc bdesc;
    memset(&bdesc, 0, sizeof(bdesc));
    bdesc.offset = 0;
    bdesc.size = hdesc.size;

    CUdeviceptr dev_ptr = 0;
    if (enc->cuExternalMemoryGetMappedBuffer(&dev_ptr, ext_mem, &bdesc) != PULSE_CUDA_SUCCESS) {
        (void)enc->cuDestroyExternalMemory(ext_mem);
        (void)enc->cuCtxPopCurrent(&prev_ctx);
        set_err(err_buf, err_cap, "cuExternalMemoryGetMappedBuffer failed");
        return -1;
    }

    uint32_t fmt = buffer_format != 0 ? buffer_format : enc->init_params.bufferFormat;

    NV_ENC_REGISTER_RESOURCE reg;
    memset(&reg, 0, sizeof(reg));
    reg.version = PULSE_NVENC_STRUCT_VERSION(4);
    reg.resourceType = PULSE_NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR;
    reg.width = width;
    reg.height = height;
    reg.pitch = stride;
    reg.resourceToRegister = (void *)(uintptr_t)dev_ptr;
    reg.bufferFormat = fmt;

    PulseNVENCStatus st = enc->fn.nvEncRegisterResource(enc->session, &reg);
    if (st != PULSE_NV_ENC_SUCCESS) {
        (void)enc->cuMemFree(dev_ptr);
        (void)enc->cuDestroyExternalMemory(ext_mem);
        (void)enc->cuCtxPopCurrent(&prev_ctx);
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncRegisterResource(CUDADEVICEPTR) failed (status=%d)", (int)st);
        return -1;
    }

    NV_ENC_MAP_INPUT_RESOURCE map_in;
    memset(&map_in, 0, sizeof(map_in));
    map_in.version = PULSE_NVENC_STRUCT_VERSION(4);
    map_in.registeredResource = reg.registeredResource;

    st = enc->fn.nvEncMapInputResource(enc->session, &map_in);
    if (st != PULSE_NV_ENC_SUCCESS) {
        (void)enc->fn.nvEncUnregisterResource(enc->session, reg.registeredResource);
        (void)enc->cuMemFree(dev_ptr);
        (void)enc->cuDestroyExternalMemory(ext_mem);
        (void)enc->cuCtxPopCurrent(&prev_ctx);
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncMapInputResource failed (status=%d)", (int)st);
        return -1;
    }

    int rc = encode_and_extract_bitstream(
        enc,
        map_in.mappedResource,
        width,
        height,
        stride,
        map_in.mappedBufferFmt != 0 ? map_in.mappedBufferFmt : fmt,
        pts_us,
        force_idr,
        out,
        err_buf,
        err_cap
    );

    (void)enc->fn.nvEncUnmapInputResource(enc->session, map_in.mappedResource);
    (void)enc->fn.nvEncUnregisterResource(enc->session, reg.registeredResource);
    (void)enc->cuMemFree(dev_ptr);
    (void)enc->cuDestroyExternalMemory(ext_mem);
    (void)enc->cuCtxPopCurrent(&prev_ctx);
    return rc;
}

int pulse_nvenc_update_rate(
    PulseNVENCEncoder *enc,
    uint32_t bitrate_kbps,
    uint32_t max_bitrate_kbps,
    char *err_buf,
    size_t err_cap
) {
    if (!enc || !enc->session || bitrate_kbps == 0) {
        set_err(err_buf, err_cap, "invalid arguments to pulse_nvenc_update_rate");
        return -1;
    }
    uint32_t avg_bps = bitrate_kbps * 1000u;
    uint32_t max_bps = (max_bitrate_kbps >= bitrate_kbps ? max_bitrate_kbps : bitrate_kbps) * 1000u;
    uint32_t vbv_bits = avg_bps / (enc->cfg.fps > 0 ? enc->cfg.fps : 60u);
    if (vbv_bits < 16384u) {
        vbv_bits = 16384u;
    }

    enc->enc_cfg.rcParams.averageBitRate = avg_bps;
    enc->enc_cfg.rcParams.maxBitRate = max_bps;
    enc->enc_cfg.rcParams.vbvBufferSize = vbv_bits;
    enc->enc_cfg.rcParams.vbvInitialDelay = vbv_bits;

    NV_ENC_RECONFIGURE_PARAMS reconf;
    memset(&reconf, 0, sizeof(reconf));
    reconf.version = PULSE_NVENC_STRUCT_VERSION(1);
    reconf.reInitEncodeParams = enc->init_params;
    reconf.reInitEncodeParams.encodeConfig = &enc->enc_cfg;

    PulseNVENCStatus st = enc->fn.nvEncReconfigureEncoder(enc->session, &reconf);
    if (st != PULSE_NV_ENC_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "nvEncReconfigureEncoder failed (status=%d)", (int)st);
        return -1;
    }
    enc->cfg.bitrate_kbps = bitrate_kbps;
    enc->cfg.max_bitrate_kbps = max_bitrate_kbps;
    return 0;
}

void pulse_nvenc_destroy(PulseNVENCEncoder *enc) {
    if (!enc) {
        return;
    }
    if (enc->session) {
        if (enc->bitstream_buf && enc->fn.nvEncDestroyBitstreamBuffer) {
            (void)enc->fn.nvEncDestroyBitstreamBuffer(enc->session, enc->bitstream_buf);
        }
        if (enc->input_buf && enc->fn.nvEncDestroyInputBuffer) {
            (void)enc->fn.nvEncDestroyInputBuffer(enc->session, enc->input_buf);
        }
        if (enc->fn.nvEncDestroyEncoder) {
            (void)enc->fn.nvEncDestroyEncoder(enc->session);
        }
    }
    if (enc->cuda_ctx && enc->cuCtxDestroy) {
        (void)enc->cuCtxDestroy(enc->cuda_ctx);
    }
    if (enc->lib_nvenc) {
        dlclose(enc->lib_nvenc);
    }
    if (enc->lib_cuda) {
        dlclose(enc->lib_cuda);
    }
    free(enc->out_scratch);
    free(enc);
}
