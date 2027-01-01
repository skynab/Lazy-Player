#import <AppKit/AppKit.h>
#import <MediaPlayer/MediaPlayer.h>

#include <memory>
#include <string>
#include <utility>

#include "desktop/media_keys.h"

// macOS sends media keys to the program that last said it was playing.
namespace lazy {
namespace {

NSString* text(const std::string& value) {
    NSString* out = [NSString stringWithUTF8String:value.c_str()];
    return out ? out : @"";  // nil if it is not UTF-8
}

}  // namespace

struct MediaKeys::Impl {
    WindowControls controls;
    NSMutableArray<NSArray*>* commands = [NSMutableArray array];  // pairs of a command and its target
    NSTimer* timer = nil;
    std::shared_ptr<int> coverVersion = std::make_shared<int>(0);  // changes with the track; main thread only
    NowPlaying shown;
    bool first = true;

    explicit Impl(WindowControls c) : controls(std::move(c)) {
        MPRemoteCommandCenter* center = [MPRemoteCommandCenter sharedCommandCenter];
        const auto now = controls.now;
        const auto play = controls.play, pause = controls.pause;
        add(center.playCommand, play);
        add(center.pauseCommand, pause);
        add(center.togglePlayPauseCommand, [now, play, pause] { now().playing ? pause() : play(); });
        add(center.nextTrackCommand, controls.next);
        add(center.previousTrackCommand, controls.previous);

        timer = [NSTimer timerWithTimeInterval:0.5 repeats:YES block:^(NSTimer*) { update(); }];
        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];  // also while a menu is open
        update();
    }

    ~Impl() {
        [timer invalidate];
        ++*coverVersion;
        for (NSArray* pair in commands) [static_cast<MPRemoteCommand*>(pair[0]) removeTarget:pair[1]];
        MPNowPlayingInfoCenter* center = [MPNowPlayingInfoCenter defaultCenter];
        center.nowPlayingInfo = nil;
        center.playbackState = MPNowPlayingPlaybackStateStopped;
    }

    void add(MPRemoteCommand* command, std::function<void()> action) {
        const auto now = controls.now;
        id target = [command addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent*) {
            if (!now().loaded) return MPRemoteCommandHandlerStatusNoActionableNowPlayingItem;
            action();
            return MPRemoteCommandHandlerStatusSuccess;
        }];
        [commands addObject:@[command, target]];
    }

    void update() {
        auto now = controls.now();
        if (!first && now == shown) return;
        const bool newTrack = first || now.loaded != shown.loaded || now.title != shown.title || now.artist != shown.artist ||
                              now.album != shown.album || now.coverUrl != shown.coverUrl;
        first = false;
        shown = std::move(now);
        MPNowPlayingInfoCenter* center = [MPNowPlayingInfoCenter defaultCenter];
        if (newTrack) {
            ++*coverVersion;
            center.nowPlayingInfo = shown.loaded ? @{
                MPMediaItemPropertyTitle: text(shown.title),
                MPMediaItemPropertyArtist: text(shown.artist),
                MPMediaItemPropertyAlbumTitle: text(shown.album),
                MPNowPlayingInfoPropertyMediaType: @(MPNowPlayingInfoMediaTypeAudio),
            } : nil;
            if (shown.loaded && !shown.coverUrl.empty()) fetchCover();
        }
        center.playbackState = !shown.loaded ? MPNowPlayingPlaybackStateStopped
                               : shown.playing ? MPNowPlayingPlaybackStatePlaying
                                               : MPNowPlayingPlaybackStatePaused;
    }

    // Adds the cover once it has arrived, unless another track has started or this has ended.
    void fetchCover() {
        NSURL* url = [NSURL URLWithString:text(shown.coverUrl)];
        if (!url) return;
        const auto current = coverVersion;
        const int version = *current;
        [[[NSURLSession sharedSession] dataTaskWithURL:url completionHandler:^(NSData* data, NSURLResponse*, NSError*) {
            NSImage* image = data ? [[NSImage alloc] initWithData:data] : nil;
            if (!image || image.size.width <= 0) return;
            dispatch_async(dispatch_get_main_queue(), ^{
                if (*current != version) return;
                MPNowPlayingInfoCenter* center = [MPNowPlayingInfoCenter defaultCenter];
                NSMutableDictionary* info = [center.nowPlayingInfo mutableCopy];
                info[MPMediaItemPropertyArtwork] = [[MPMediaItemArtwork alloc] initWithBoundsSize:image.size
                                                                                   requestHandler:^NSImage*(CGSize) {
                                                                                       return image;
                                                                                   }];
                center.nowPlayingInfo = info;
            });
        }] resume];
    }
};

MediaKeys::MediaKeys(WindowControls controls, std::function<void()>) : impl_(std::make_unique<Impl>(std::move(controls))) {}
MediaKeys::~MediaKeys() = default;

}  // namespace lazy
