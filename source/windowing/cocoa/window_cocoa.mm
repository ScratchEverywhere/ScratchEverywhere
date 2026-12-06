#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include "input_cocoa.hpp"
#include "window_cocoa.hpp"
#include <input.hpp>
#include <log.hpp>
#include <renderer.hpp>

static NSString *toNSString(const std::string &s) {
    NSString *str = [NSString stringWithUTF8String:s.c_str()];
    return str ? str : @"";
}

@interface SECocoaView : NSView
@end

@implementation SECocoaView

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
    }
    return self;
}

- (CALayer *)makeBackingLayer {
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.framebufferOnly = YES;
    layer.opaque = YES;
    return layer;
}

- (void)updateDrawableSize {
    CAMetalLayer *layer = (CAMetalLayer *)self.layer;
    if (!layer) return;
    const CGFloat scale = self.window ? self.window.backingScaleFactor : (NSScreen.mainScreen ? NSScreen.mainScreen.backingScaleFactor : 1.0);
    const NSSize size = self.bounds.size;
    layer.contentsScale = scale;
    layer.drawableSize = CGSizeMake(MAX(1.0, round(size.width * scale)), MAX(1.0, round(size.height * scale)));
}

- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    [self updateDrawableSize];
}

- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    [self updateDrawableSize];
}

- (void)setFrameSize:(NSSize)newSize {
    [super setFrameSize:newSize];
    [self updateDrawableSize];
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    return YES;
}

- (void)keyDown:(NSEvent *)event {
}

- (void)keyUp:(NSEvent *)event {
}

@end

@interface SECocoaDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, assign) WindowCocoa *owner;
- (void)requestQuit:(id)sender;
@end

@implementation SECocoaDelegate

- (BOOL)windowShouldClose:(NSWindow *)sender {
    if (_owner) _owner->requestClose();
    return NO;
}

- (void)requestQuit:(id)sender {
    if (_owner) _owner->requestClose();
}

- (void)windowDidResize:(NSNotification *)notification {
    if (_owner) _owner->markResized();
}

- (void)windowDidChangeBackingProperties:(NSNotification *)notification {
    if (_owner) _owner->markResized();
}

- (void)windowDidEndLiveResize:(NSNotification *)notification {
    if (_owner) _owner->markResized();
}

@end

struct WindowCocoa::Impl {
    NSWindow *window = nil;
    SECocoaView *view = nil;
    SECocoaDelegate *delegate = nil;
};

static void setupApplication(SECocoaDelegate *delegate) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

    if ([NSApp mainMenu] == nil) {
        NSMenu *menuBar = [[NSMenu alloc] init];
        NSMenuItem *appItem = [[NSMenuItem alloc] init];
        [menuBar addItem:appItem];

        NSMenu *appMenu = [[NSMenu alloc] init];
        NSMenuItem *quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit Scratch Everywhere!"
                                                          action:@selector(requestQuit:)
                                                   keyEquivalent:@"q"];
        quitItem.target = delegate;
        [appMenu addItem:quitItem];
        [appItem setSubmenu:appMenu];

        [NSApp setMainMenu:menuBar];
    }

    [NSApp finishLaunching];
}

WindowCocoa::WindowCocoa(int w, int h, const std::string &title) {
    Input::setGlobalInputDevice(new InputDevice_Cocoa);

    @autoreleasepool {
        impl = new Impl;
        impl->delegate = [[SECocoaDelegate alloc] init];
        impl->delegate.owner = this;

        setupApplication(impl->delegate);

        const NSRect contentRect = NSMakeRect(0, 0, w, h);
        const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;

        impl->window = [[NSWindow alloc] initWithContentRect:contentRect
                                                   styleMask:style
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
        if (!impl->window) {
            error = "Failed to create NSWindow";
            return;
        }

        impl->window.title = toNSString(title);
        impl->window.releasedWhenClosed = NO;
        impl->window.delegate = impl->delegate;
        impl->window.acceptsMouseMovedEvents = YES;

        impl->view = [[SECocoaView alloc] initWithFrame:contentRect];
        impl->window.contentView = impl->view;

        [impl->window center];
        [impl->window makeKeyAndOrderFront:nil];
        [impl->window makeFirstResponder:impl->view];

        if (@available(macOS 14.0, *)) {
            [NSApp activate];
        } else {
            [NSApp activateIgnoringOtherApps:YES];
        }

        if (![impl->view.layer isKindOfClass:[CAMetalLayer class]]) {
            error = "Content view did not create a CAMetalLayer";
            return;
        }

        [impl->view updateDrawableSize];
        const NSRect backing = [impl->view convertRectToBacking:impl->view.bounds];
        width = static_cast<int>(backing.size.width);
        height = static_cast<int>(backing.size.height);
        pixelDensity = static_cast<float>(impl->window.backingScaleFactor);
    }
}

WindowCocoa::~WindowCocoa() {
    cleanup();
    delete impl;
    impl = nullptr;
}

void WindowCocoa::cleanup() {
    if (cleanedUp || !impl) return;
    cleanedUp = true;

    @autoreleasepool {
        impl->delegate.owner = nullptr;
        if (impl->window) {
            impl->window.delegate = nil;
            [impl->window orderOut:nil];
            [impl->window close];
        }
        impl->view = nil;
        impl->window = nil;
        impl->delegate = nil;
    }
}

bool WindowCocoa::shouldClose() {
    return closeRequested;
}

void WindowCocoa::pollEvents() {
    if (!impl || cleanedUp) return;

    @autoreleasepool {
        for (;;) {
            NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                untilDate:[NSDate distantPast]
                                                   inMode:NSDefaultRunLoopMode
                                                  dequeue:YES];
            if (!event) break;
            [NSApp sendEvent:event];
        }
        [NSApp updateWindows];

        if (resizePending) {
            resizePending = false;
            const NSRect backing = [impl->view convertRectToBacking:impl->view.bounds];
            pixelDensity = static_cast<float>(impl->window.backingScaleFactor);
            resize(static_cast<int>(backing.size.width), static_cast<int>(backing.size.height));
        }
    }
}

void WindowCocoa::swapBuffers() {
}

void WindowCocoa::resize(int w, int h) {
    width = w;
    height = h;

    Render::setRenderScale();
    Render::resizeSVGs();
}

int WindowCocoa::getWidth() const {
    return width;
}

int WindowCocoa::getHeight() const {
    return height;
}

float WindowCocoa::getPixelDensity() const {
    return pixelDensity;
}

void *WindowCocoa::getHandle() {
    return impl ? (__bridge void *)impl->window : nullptr;
}

void *WindowCocoa::getMetalLayer() {
    return impl && impl->view ? (__bridge void *)impl->view.layer : nullptr;
}

bool WindowCocoa::isVisible() const {
    if (!impl || !impl->window) return false;
    return !impl->window.miniaturized;
}

void WindowCocoa::requestClose() {
    closeRequested = true;
}

void WindowCocoa::markResized() {
    resizePending = true;
}
