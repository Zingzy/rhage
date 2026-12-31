#import <CoreAudio/CoreAudioTypes.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "input_darwin.h"
#include "sck_capture_darwin.h"

static inline uint64_t sck_monotonic_now_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static void write_err(char *buf, size_t len, const char *msg) {
    if (!buf || len == 0) return;
    if (!msg) {
        buf[0] = '\0';
        return;
    }
    snprintf(buf, len, "%s", msg);
}

void sck_main_display_pixel_size(int32_t *out_w, int32_t *out_h) {
    CGDirectDisplayID mainID = CGMainDisplayID();
    int32_t w = (int32_t)CGDisplayPixelsWide(mainID);
    int32_t h = (int32_t)CGDisplayPixelsHigh(mainID);
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(mainID);
    if (mode != NULL) {
        size_t pw = CGDisplayModeGetPixelWidth(mode);
        size_t ph = CGDisplayModeGetPixelHeight(mode);
        if (pw > 0 && ph > 0) {
            w = (int32_t)pw;
            h = (int32_t)ph;
        }
        CGDisplayModeRelease(mode);
    }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
}

#define SCK_AUDIO_FRAME_SAMPLES 960
#define SCK_AUDIO_FRAME_BYTES   (SCK_AUDIO_FRAME_SAMPLES * 2 * 2)
#define SCK_AUDIO_RING_SLOTS    32

typedef struct SCKAudioSlot {
    uint8_t pcm[SCK_AUDIO_FRAME_BYTES];
    uint64_t ts_us;
} SCKAudioSlot;

@class RhageSCKDelegate;

@interface RhageSCKCapture : NSObject {
@public
    pthread_mutex_t mu;
    pthread_cond_t cond;

    int32_t req_width;
    int32_t req_height;
    int32_t actual_width;
    int32_t actual_height;
    int32_t fps;
    int32_t chroma_mode;
    int32_t capture_audio;
    int32_t hide_remote_cursor;

    CVPixelBufferRef pending_pb;
    uint64_t pending_ts_ns;
    float pending_dirty_pct;
    int32_t pending_dirty_rects;
    int32_t pending_has_dirty;

    int32_t started;
    int32_t stopped;

    pthread_mutex_t audio_mu;
    pthread_cond_t audio_cond;
    int32_t audio_stopped;
    uint64_t audio_start_ns;
    int16_t audio_accum[SCK_AUDIO_FRAME_SAMPLES * 2];
    int32_t audio_accum_frames;
    SCKAudioSlot audio_ring[SCK_AUDIO_RING_SLOTS];
    int32_t audio_head;
    int32_t audio_tail;
    int32_t audio_count;
}
@property (nonatomic, strong) SCStream *stream;
@property (nonatomic, strong) RhageSCKDelegate *delegate;
@property (nonatomic, strong) dispatch_queue_t queue;
@property (nonatomic, strong) dispatch_queue_t audioQueue;
@end

@implementation RhageSCKCapture

- (instancetype)init {
    self = [super init];
    if (self) {
        pthread_mutex_init(&mu, NULL);
        pthread_cond_init(&cond, NULL);
        pthread_mutex_init(&audio_mu, NULL);
        pthread_cond_init(&audio_cond, NULL);
    }
    return self;
}

- (void)dealloc {
    pthread_mutex_lock(&mu);
    if (pending_pb != NULL) {
        CVPixelBufferRelease(pending_pb);
        pending_pb = NULL;
    }
    pthread_mutex_unlock(&mu);
    pthread_cond_destroy(&audio_cond);
    pthread_mutex_destroy(&audio_mu);
    pthread_cond_destroy(&cond);
    pthread_mutex_destroy(&mu);
}

@end

static inline int16_t sck_float_to_s16(float v) {
    if (isnan(v)) return 0;
    if (v >= 1.0f) return 32767;
    if (v <= -1.0f) return -32768;
    long s = lroundf(v * 32767.0f);
    if (s > 32767) return 32767;
    if (s < -32768) return -32768;
    return (int16_t)s;
}

int32_t sck_convert_float32_to_pcm16_interleaved(
    const float *left_or_interleaved,
    const float *right_planar,
    int32_t num_frames,
    int32_t src_channels,
    int32_t non_interleaved,
    int16_t *out_stereo_pcm16
) {
    if (!left_or_interleaved || !out_stereo_pcm16 || num_frames <= 0 || src_channels <= 0) {
        return 0;
    }
    if (src_channels == 1) {
        for (int32_t i = 0; i < num_frames; i++) {
            int16_t s = sck_float_to_s16(left_or_interleaved[i]);
            out_stereo_pcm16[i * 2] = s;
            out_stereo_pcm16[i * 2 + 1] = s;
        }
        return num_frames;
    }
    if (non_interleaved) {
        const float *rptr = right_planar ? right_planar : left_or_interleaved;
        for (int32_t i = 0; i < num_frames; i++) {
            out_stereo_pcm16[i * 2] = sck_float_to_s16(left_or_interleaved[i]);
            out_stereo_pcm16[i * 2 + 1] = sck_float_to_s16(rptr[i]);
        }
        return num_frames;
    }
    for (int32_t i = 0; i < num_frames; i++) {
        out_stereo_pcm16[i * 2] = sck_float_to_s16(left_or_interleaved[i * src_channels]);
        out_stereo_pcm16[i * 2 + 1] = sck_float_to_s16(left_or_interleaved[i * src_channels + 1]);
    }
    return num_frames;
}

static void sck_push_audio_pcm16(RhageSCKCapture *cap, const int16_t *stereo_samples, int32_t num_frames) {
    if (!cap || !stereo_samples || num_frames <= 0) return;
    pthread_mutex_lock(&cap->audio_mu);
    if (cap->audio_stopped) {
        pthread_mutex_unlock(&cap->audio_mu);
        return;
    }
    uint64_t now_ns = sck_monotonic_now_ns();
    if (cap->audio_start_ns == 0) cap->audio_start_ns = now_ns;
    uint64_t ts_us = (now_ns > cap->audio_start_ns) ? ((now_ns - cap->audio_start_ns) / 1000ULL) : 0;

    int32_t off = 0;
    while (off < num_frames) {
        int32_t need = SCK_AUDIO_FRAME_SAMPLES - cap->audio_accum_frames;
        int32_t take = num_frames - off;
        if (take > need) take = need;

        memcpy(
            cap->audio_accum + cap->audio_accum_frames * 2,
            stereo_samples + off * 2,
            (size_t)take * 2 * sizeof(int16_t)
        );
        cap->audio_accum_frames += take;
        off += take;

        if (cap->audio_accum_frames == SCK_AUDIO_FRAME_SAMPLES) {
            if (cap->audio_count == SCK_AUDIO_RING_SLOTS) {
                cap->audio_head = (cap->audio_head + 1) % SCK_AUDIO_RING_SLOTS;
                cap->audio_count--;
            }
            SCKAudioSlot *slot = &cap->audio_ring[cap->audio_tail];
            memcpy(slot->pcm, cap->audio_accum, SCK_AUDIO_FRAME_BYTES);
            slot->ts_us = ts_us;
            cap->audio_tail = (cap->audio_tail + 1) % SCK_AUDIO_RING_SLOTS;
            cap->audio_count++;
            cap->audio_accum_frames = 0;
            pthread_cond_signal(&cap->audio_cond);
        }
    }
    pthread_mutex_unlock(&cap->audio_mu);
}

static void sck_handle_audio_sample_buffer(RhageSCKCapture *cap, CMSampleBufferRef sampleBuffer) {
    if (!cap || !cap->capture_audio || !sampleBuffer || !CMSampleBufferDataIsReady(sampleBuffer)) return;
    CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sampleBuffer);
    const AudioStreamBasicDescription *asbd = fmt ? CMAudioFormatDescriptionGetStreamBasicDescription(fmt) : NULL;
    if (!asbd || asbd->mFormatID != kAudioFormatLinearPCM || asbd->mChannelsPerFrame == 0) return;

    _Alignas(AudioBufferList) uint8_t abl_storage[sizeof(AudioBufferList) + sizeof(AudioBuffer) * 4];
    AudioBufferList *abl = (AudioBufferList *)abl_storage;
    CMBlockBufferRef blockBuf = NULL;
    OSStatus st = CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(
        sampleBuffer,
        NULL,
        abl,
        sizeof(abl_storage),
        kCFAllocatorDefault,
        kCFAllocatorDefault,
        kCMSampleBufferFlag_AudioBufferList_Assure16ByteAlignment,
        &blockBuf
    );
    if (st != noErr || blockBuf == NULL || abl->mNumberBuffers == 0) {
        if (blockBuf) CFRelease(blockBuf);
        return;
    }

    int32_t num_frames = (int32_t)CMSampleBufferGetNumSamples(sampleBuffer);
    if (num_frames <= 0) {
        CFRelease(blockBuf);
        return;
    }

    int32_t is_float = (asbd->mFormatFlags & kAudioFormatFlagIsFloat) != 0;
    int32_t non_interleaved = (asbd->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    int32_t channels = (int32_t)asbd->mChannelsPerFrame;

    if (is_float && asbd->mBitsPerChannel == 32 && abl->mBuffers[0].mData != NULL) {
        const float *p0 = (const float *)abl->mBuffers[0].mData;
        const float *p1 = NULL;
        uint32_t avail_frames = 0;
        if (channels == 1) {
            avail_frames = abl->mBuffers[0].mDataByteSize / (uint32_t)sizeof(float);
        } else if (non_interleaved) {
            avail_frames = abl->mBuffers[0].mDataByteSize / (uint32_t)sizeof(float);
            if (abl->mNumberBuffers >= 2 && abl->mBuffers[1].mData != NULL) {
                p1 = (const float *)abl->mBuffers[1].mData;
                uint32_t avail1 = abl->mBuffers[1].mDataByteSize / (uint32_t)sizeof(float);
                if (avail1 < avail_frames) avail_frames = avail1;
            }
        } else {
            uint32_t frame_bytes = (uint32_t)channels * (uint32_t)sizeof(float);
            avail_frames = (frame_bytes > 0) ? (abl->mBuffers[0].mDataByteSize / frame_bytes) : 0;
        }
        if ((uint32_t)num_frames > avail_frames) {
            num_frames = (int32_t)avail_frames;
        }
        if (num_frames > 0) {
            int16_t stack_buf[2048 * 2];
            int16_t *dst = (num_frames <= 2048) ? stack_buf : (int16_t *)malloc((size_t)num_frames * 2 * sizeof(int16_t));
            if (dst) {
                int32_t written = sck_convert_float32_to_pcm16_interleaved(p0, p1, num_frames, channels, non_interleaved, dst);
                if (written > 0) sck_push_audio_pcm16(cap, dst, written);
                if (dst != stack_buf) free(dst);
            }
        }
    } else if (!is_float && asbd->mBitsPerChannel == 16 && !non_interleaved && channels == 2 && abl->mBuffers[0].mData) {
        uint32_t avail_frames = abl->mBuffers[0].mDataByteSize / (uint32_t)(2 * sizeof(int16_t));
        if ((uint32_t)num_frames > avail_frames) {
            num_frames = (int32_t)avail_frames;
        }
        if (num_frames > 0) {
            sck_push_audio_pcm16(cap, (const int16_t *)abl->mBuffers[0].mData, num_frames);
        }
    }

    CFRelease(blockBuf);
}

@interface RhageSCKDelegate : NSObject <SCStreamOutput, SCStreamDelegate>
@property (nonatomic, weak) RhageSCKCapture *owner;
@end

@implementation RhageSCKDelegate

- (void)stream:(SCStream *)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type {
    (void)stream;
    if (!sampleBuffer || !CMSampleBufferIsValid(sampleBuffer)) return;
    RhageSCKCapture *cap = self.owner;
    if (!cap) return;

    if (@available(macOS 13.0, *)) {
        if (type == SCStreamOutputTypeAudio) {
            sck_handle_audio_sample_buffer(cap, sampleBuffer);
            return;
        }
    }
    if (type != SCStreamOutputTypeScreen) return;

    float dirty_pct = 100.0f;
    int32_t dirty_rects = 0;
    int32_t has_dirty = 0;

    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
    if (attachments != NULL && CFArrayGetCount(attachments) > 0) {
        CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
        if (dict != NULL) {
            NSNumber *statusNum = (__bridge NSNumber *)CFDictionaryGetValue(dict, (__bridge const void *)SCStreamFrameInfoStatus);
            if (statusNum != nil) {
                SCFrameStatus st = (SCFrameStatus)[statusNum integerValue];
                if (st != SCFrameStatusComplete) return;
            }
            NSArray *rects = (__bridge NSArray *)CFDictionaryGetValue(dict, (__bridge const void *)SCStreamFrameInfoDirtyRects);
            if (rects != nil && [rects count] > 0) {
                double area = 0.0;
                for (id item in rects) {
                    CGRect r = CGRectZero;
                    if ([item isKindOfClass:[NSValue class]]) {
                        r = [(NSValue *)item rectValue];
                    } else if (CFGetTypeID((__bridge CFTypeRef)item) == CFDictionaryGetTypeID()) {
                        CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)item, &r);
                    }
                    if (r.size.width > 0 && r.size.height > 0) {
                        area += (double)r.size.width * (double)r.size.height;
                        dirty_rects++;
                    }
                }
                if (dirty_rects > 0) {
                    has_dirty = 1;
                    double total_area = (double)cap->actual_width * (double)cap->actual_height;
                    if (total_area > 0) {
                        double pct = (area / total_area) * 100.0;
                        if (pct > 100.0) pct = 100.0;
                        dirty_pct = (float)pct;
                    }
                }
            }
        }
    }

    CVImageBufferRef img = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!img) return;

    CVPixelBufferRetain(img);
    uint64_t now_ns = sck_monotonic_now_ns();

    pthread_mutex_lock(&cap->mu);
    if (cap->stopped) {
        pthread_mutex_unlock(&cap->mu);
        CVPixelBufferRelease(img);
        return;
    }
    if (cap->pending_pb != NULL) {
        CVPixelBufferRelease(cap->pending_pb);
    }
    cap->pending_pb = img;
    cap->pending_ts_ns = now_ns;
    cap->pending_dirty_pct = dirty_pct;
    cap->pending_dirty_rects = dirty_rects;
    cap->pending_has_dirty = has_dirty;
    cap->actual_width = (int32_t)CVPixelBufferGetWidth(img);
    cap->actual_height = (int32_t)CVPixelBufferGetHeight(img);
    pthread_cond_signal(&cap->cond);
    pthread_mutex_unlock(&cap->mu);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    (void)error;
    RhageSCKCapture *cap = self.owner;
    if (!cap) return;
    pthread_mutex_lock(&cap->mu);
    cap->stopped = 1;
    pthread_cond_broadcast(&cap->cond);
    pthread_mutex_unlock(&cap->mu);
    pthread_mutex_lock(&cap->audio_mu);
    cap->audio_stopped = 1;
    pthread_cond_broadcast(&cap->audio_cond);
    pthread_mutex_unlock(&cap->audio_mu);
}

@end

SCKCaptureHandle *sck_capture_create(
    int32_t width,
    int32_t height,
    int32_t fps,
    int32_t chroma_mode,
    char *err_buf,
    size_t err_buf_len
) {
    return sck_capture_create_ex(width, height, fps, chroma_mode, 0, err_buf, err_buf_len);
}

SCKCaptureHandle *sck_capture_create_ex(
    int32_t width,
    int32_t height,
    int32_t fps,
    int32_t chroma_mode,
    int32_t capture_audio,
    char *err_buf,
    size_t err_buf_len
) {
    return sck_capture_create_with_options(width, height, fps, chroma_mode, capture_audio, 0, err_buf, err_buf_len);
}

SCKCaptureHandle *sck_capture_create_with_options(
    int32_t width,
    int32_t height,
    int32_t fps,
    int32_t chroma_mode,
    int32_t capture_audio,
    int32_t hide_remote_cursor,
    char *err_buf,
    size_t err_buf_len
) {
    if (!sck_preflight_screen_capture()) {
        write_err(
            err_buf,
            err_buf_len,
            "macOS Screen Recording permission is not granted. Enable it in System Settings -> Privacy & Security -> Screen & System Audio Recording, or use DemoCapture."
        );
        return NULL;
    }
    if (width <= 0) width = 1920;
    if (height <= 0) height = 1080;
    if (fps <= 0) fps = 60;

    @autoreleasepool {
        RhageSCKCapture *cap = [[RhageSCKCapture alloc] init];
        if (!cap) {
            write_err(err_buf, err_buf_len, "out of memory allocating RhageSCKCapture");
            return NULL;
        }
        cap->req_width = width;
        cap->req_height = height;
        cap->actual_width = width;
        cap->actual_height = height;
        cap->fps = fps;
        cap->chroma_mode = (chroma_mode == 1) ? 1 : 0;
        cap->capture_audio = capture_audio ? 1 : 0;
        cap->hide_remote_cursor = hide_remote_cursor ? 1 : 0;
        return (SCKCaptureHandle *)CFBridgingRetain(cap);
    }
}

int32_t sck_capture_start(SCKCaptureHandle *cap_handle, char *err_buf, size_t err_buf_len) {
    if (!cap_handle) {
        write_err(err_buf, err_buf_len, "nil capture handle");
        return -1;
    }
    if (!sck_preflight_screen_capture()) {
        write_err(err_buf, err_buf_len, "macOS Screen Recording permission is not granted.");
        return -1;
    }

    @autoreleasepool {
        RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;
        if (@available(macOS 12.3, *)) {
            __block SCShareableContent *content = nil;
            __block NSError *contentErr = nil;
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);

            [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                       onScreenWindowsOnly:YES
                                                         completionHandler:^(SCShareableContent *sc, NSError *err) {
                content = sc;
                contentErr = err;
                dispatch_semaphore_signal(sem);
            }];

            dispatch_time_t waitTime = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC));
            if (dispatch_semaphore_wait(sem, waitTime) != 0) {
                write_err(err_buf, err_buf_len, "ScreenCaptureKit timed out enumerating displays");
                return -1;
            }

            if (contentErr != nil || content == nil) {
                const char *desc = contentErr ? [[contentErr localizedDescription] UTF8String] : "unknown error";
                write_err(err_buf, err_buf_len, desc);
                return -1;
            }

            CGDirectDisplayID mainID = CGMainDisplayID();
            SCDisplay *targetDisplay = nil;
            for (SCDisplay *d in content.displays) {
                if (d.displayID == mainID) {
                    targetDisplay = d;
                    break;
                }
            }
            if (targetDisplay == nil && [content.displays count] > 0) {
                targetDisplay = [content.displays objectAtIndex:0];
            }
            if (targetDisplay == nil) {
                write_err(err_buf, err_buf_len, "ScreenCaptureKit found no active displays");
                return -1;
            }

            SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:targetDisplay excludingWindows:@[]];
            SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
            cfg.width = (size_t)cap->req_width;
            cfg.height = (size_t)cap->req_height;
            cfg.minimumFrameInterval = CMTimeMake(1, cap->fps);
            if (@available(macOS 14.0, *)) {
                cfg.captureResolution = SCCaptureResolutionBest;
            }
            cfg.pixelFormat = (cap->chroma_mode == 1)
                ? kCVPixelFormatType_32BGRA
                : kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
            cfg.showsCursor = cap->hide_remote_cursor ? NO : YES;
            cfg.scalesToFit = YES;
            cfg.queueDepth = 3;
            if (@available(macOS 13.0, *)) {
                if (cap->capture_audio) {
                    cfg.capturesAudio = YES;
                    cfg.sampleRate = 48000;
                    cfg.channelCount = 2;
                    cfg.excludesCurrentProcessAudio = YES;
                }
            }

            RhageSCKDelegate *delegate = [[RhageSCKDelegate alloc] init];
            delegate.owner = cap;

            SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:delegate];
            dispatch_queue_t q = dispatch_queue_create("dev.rhage.sck.capture", DISPATCH_QUEUE_SERIAL);
            dispatch_queue_t aq = nil;

            NSError *addErr = nil;
            BOOL added = [stream addStreamOutput:delegate
                                            type:SCStreamOutputTypeScreen
                              sampleHandlerQueue:q
                                           error:&addErr];
            if (!added) {
                const char *desc = addErr ? [[addErr localizedDescription] UTF8String] : "addStreamOutput failed";
                write_err(err_buf, err_buf_len, desc);
                return -1;
            }

            if (@available(macOS 13.0, *)) {
                if (cap->capture_audio) {
                    aq = dispatch_queue_create("dev.rhage.sck.audio", DISPATCH_QUEUE_SERIAL);
                    NSError *audioAddErr = nil;
                    BOOL audioAdded = [stream addStreamOutput:delegate
                                                         type:SCStreamOutputTypeAudio
                                           sampleHandlerQueue:aq
                                                        error:&audioAddErr];
                    if (!audioAdded) {
                        const char *desc = audioAddErr ? [[audioAddErr localizedDescription] UTF8String] : "addStreamOutput(audio) failed";
                        write_err(err_buf, err_buf_len, desc);
                        return -1;
                    }
                }
            }

            NSObject *startLock = [[NSObject alloc] init];
            __block BOOL start_cancelled = NO;
            __block BOOL start_completed = NO;
            __block NSError *startErr = nil;
            dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
            [stream startCaptureWithCompletionHandler:^(NSError *err) {
                BOOL should_stop = NO;
                @synchronized(startLock) {
                    start_completed = YES;
                    if (start_cancelled) {
                        should_stop = (err == nil);
                    } else {
                        startErr = err;
                    }
                }
                if (should_stop) {
                    [stream stopCaptureWithCompletionHandler:^(NSError *stopErr) {
                        (void)stopErr;
                    }];
                }
                dispatch_semaphore_signal(startSem);
            }];
            dispatch_time_t startWait = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC));
            if (dispatch_semaphore_wait(startSem, startWait) != 0) {
                BOOL already_started = NO;
                @synchronized(startLock) {
                    start_cancelled = YES;
                    already_started = (start_completed && startErr == nil);
                }
                delegate.owner = nil;
                if (already_started) {
                    [stream stopCaptureWithCompletionHandler:^(NSError *stopErr) {
                        (void)stopErr;
                    }];
                }
                write_err(err_buf, err_buf_len, "ScreenCaptureKit startCapture timed out");
                return -1;
            }
            if (startErr != nil) {
                delegate.owner = nil;
                const char *desc = [[startErr localizedDescription] UTF8String];
                write_err(err_buf, err_buf_len, desc);
                return -1;
            }

            pthread_mutex_lock(&cap->mu);
            cap.stream = stream;
            cap.delegate = delegate;
            cap.queue = q;
            cap.audioQueue = aq;
            cap->started = 1;
            cap->stopped = 0;
            pthread_mutex_unlock(&cap->mu);

            pthread_mutex_lock(&cap->audio_mu);
            cap->audio_stopped = 0;
            cap->audio_start_ns = sck_monotonic_now_ns();
            cap->audio_accum_frames = 0;
            cap->audio_head = 0;
            cap->audio_tail = 0;
            cap->audio_count = 0;
            pthread_mutex_unlock(&cap->audio_mu);
            return 0;
        } else {
            write_err(err_buf, err_buf_len, "ScreenCaptureKit requires macOS 12.3 or newer");
            return -1;
        }
    }
}

void sck_capture_stop(SCKCaptureHandle *cap_handle) {
    if (!cap_handle) return;
    @autoreleasepool {
        RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;
        pthread_mutex_lock(&cap->mu);
        cap->stopped = 1;
        SCStream *stream = cap.stream;
        RhageSCKDelegate *delegate = cap.delegate;
        cap.stream = nil;
        cap.delegate = nil;
        cap.queue = nil;
        cap.audioQueue = nil;
        cap->started = 0;
        if (cap->pending_pb != NULL) {
            CVPixelBufferRelease(cap->pending_pb);
            cap->pending_pb = NULL;
        }
        pthread_cond_broadcast(&cap->cond);
        pthread_mutex_unlock(&cap->mu);

        pthread_mutex_lock(&cap->audio_mu);
        cap->audio_stopped = 1;
        cap->audio_count = 0;
        cap->audio_accum_frames = 0;
        pthread_cond_broadcast(&cap->audio_cond);
        pthread_mutex_unlock(&cap->audio_mu);

        if (stream != nil) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [stream stopCaptureWithCompletionHandler:^(NSError *err) {
                (void)err;
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2 * NSEC_PER_SEC)));
        }
        if (delegate != nil) {
            delegate.owner = nil;
        }
    }
}

void sck_capture_destroy(SCKCaptureHandle *cap_handle) {
    if (!cap_handle) return;
    sck_capture_stop(cap_handle);
    @autoreleasepool {
        RhageSCKCapture *cap = CFBridgingRelease(cap_handle);
        (void)cap;
    }
}

int32_t sck_capture_audio_enabled(SCKCaptureHandle *cap_handle) {
    if (!cap_handle) return 0;
    RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;
    return cap->capture_audio;
}

int32_t sck_capture_shows_cursor(SCKCaptureHandle *cap_handle) {
    if (!cap_handle) return 1;
    RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;
    return cap->hide_remote_cursor ? 0 : 1;
}

int32_t sck_capture_wait_audio(
    SCKCaptureHandle *cap_handle,
    int32_t timeout_ms,
    uint8_t *out_pcm,
    int32_t out_cap,
    uint64_t *out_ts_us
) {
    if (!cap_handle || !out_pcm || out_cap < SCK_AUDIO_FRAME_BYTES) return -1;
    RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;
    if (!cap->capture_audio) return -1;

    pthread_mutex_lock(&cap->audio_mu);
    if (cap->audio_count == 0 && !cap->audio_stopped && timeout_ms > 0) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        struct timespec ts;
        uint64_t add_ns = (uint64_t)timeout_ms * 1000000ULL;
        uint64_t nsec = (uint64_t)tv.tv_usec * 1000ULL + add_ns;
        ts.tv_sec = tv.tv_sec + (time_t)(nsec / 1000000000ULL);
        ts.tv_nsec = (long)(nsec % 1000000000ULL);
        while (cap->audio_count == 0 && !cap->audio_stopped) {
            if (pthread_cond_timedwait(&cap->audio_cond, &cap->audio_mu, &ts) == ETIMEDOUT) break;
        }
    }
    if (cap->audio_count == 0) {
        int32_t stopped = cap->audio_stopped;
        pthread_mutex_unlock(&cap->audio_mu);
        return stopped ? -1 : 0;
    }
    SCKAudioSlot *slot = &cap->audio_ring[cap->audio_head];
    memcpy(out_pcm, slot->pcm, SCK_AUDIO_FRAME_BYTES);
    if (out_ts_us) *out_ts_us = slot->ts_us;
    cap->audio_head = (cap->audio_head + 1) % SCK_AUDIO_RING_SLOTS;
    cap->audio_count--;
    pthread_mutex_unlock(&cap->audio_mu);
    return SCK_AUDIO_FRAME_BYTES;
}

int32_t sck_capture_width(SCKCaptureHandle *cap_handle) {
    if (!cap_handle) return 0;
    RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;
    pthread_mutex_lock(&cap->mu);
    int32_t w = cap->actual_width;
    pthread_mutex_unlock(&cap->mu);
    return w;
}

int32_t sck_capture_height(SCKCaptureHandle *cap_handle) {
    if (!cap_handle) return 0;
    RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;
    pthread_mutex_lock(&cap->mu);
    int32_t h = cap->actual_height;
    pthread_mutex_unlock(&cap->mu);
    return h;
}

int32_t sck_capture_wait_frame(SCKCaptureHandle *cap_handle, int32_t timeout_ms, SCKCapturedFrame *out) {
    if (!cap_handle || !out) return -1;
    memset(out, 0, sizeof(*out));
    RhageSCKCapture *cap = (__bridge RhageSCKCapture *)cap_handle;

    pthread_mutex_lock(&cap->mu);
    if (cap->pending_pb == NULL && !cap->stopped && timeout_ms > 0) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        struct timespec ts;
        uint64_t add_ns = (uint64_t)timeout_ms * 1000000ULL;
        uint64_t nsec = (uint64_t)tv.tv_usec * 1000ULL + add_ns;
        ts.tv_sec = tv.tv_sec + (time_t)(nsec / 1000000000ULL);
        ts.tv_nsec = (long)(nsec % 1000000000ULL);
        while (cap->pending_pb == NULL && !cap->stopped) {
            if (pthread_cond_timedwait(&cap->cond, &cap->mu, &ts) == ETIMEDOUT) break;
        }
    }
    if (cap->pending_pb == NULL) {
        int32_t stopped = cap->stopped;
        pthread_mutex_unlock(&cap->mu);
        return stopped ? -1 : 0;
    }

    CVPixelBufferRef pb = cap->pending_pb;
    uint64_t ts_ns = cap->pending_ts_ns;
    out->pixel_buffer = (void *)pb;
    out->width = cap->actual_width;
    out->height = cap->actual_height;
    out->dirty_pct = cap->pending_dirty_pct;
    out->dirty_rects = cap->pending_dirty_rects;
    out->has_dirty = cap->pending_has_dirty;
    cap->pending_pb = NULL;
    pthread_mutex_unlock(&cap->mu);

    uint64_t now_ns = sck_monotonic_now_ns();
    out->grab_us = (now_ns > ts_ns) ? (uint32_t)((now_ns - ts_ns) / 1000ULL) : 0;
    return 1;
}
