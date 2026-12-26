#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>
#include <TargetConditionals.h>

#include "input_cocoa.hpp"
#include "window_cocoa.hpp"
#include <algorithm>
#include <input.hpp>
#include <log.hpp>
#include <os.hpp>
#include <renderer.hpp>
#include <utf8.hpp>

static NSString *toNSString(const std::string &s) {
    NSString *str = [NSString stringWithUTF8String:s.c_str()];
    return str ? str : @"";
}

@interface SECocoaView : NSView
@property(nonatomic, assign) BOOL usesOpenGL;
@property(nonatomic, strong) NSOpenGLContext *glContext;
- (instancetype)initWithFrame:(NSRect)frame openGL:(BOOL)openGL;
- (void)updateDrawableSize;
@end

static const char *keyNameForCode(unsigned short code) {
    switch (code) {
    case 0:
        return "a";
    case 1:
        return "s";
    case 2:
        return "d";
    case 3:
        return "f";
    case 4:
        return "h";
    case 5:
        return "g";
    case 6:
        return "z";
    case 7:
        return "x";
    case 8:
        return "c";
    case 9:
        return "v";
    case 11:
        return "b";
    case 12:
        return "q";
    case 13:
        return "w";
    case 14:
        return "e";
    case 15:
        return "r";
    case 16:
        return "y";
    case 17:
        return "t";
    case 18:
        return "1";
    case 19:
        return "2";
    case 20:
        return "3";
    case 21:
        return "4";
    case 22:
        return "6";
    case 23:
        return "5";
    case 24:
        return "=";
    case 25:
        return "9";
    case 26:
        return "7";
    case 27:
        return "-";
    case 28:
        return "8";
    case 29:
        return "0";
    case 30:
        return "]";
    case 31:
        return "o";
    case 32:
        return "u";
    case 33:
        return "[";
    case 34:
        return "i";
    case 35:
        return "p";
    case 36:
        return "enter";
    case 37:
        return "l";
    case 38:
        return "j";
    case 39:
        return "'";
    case 40:
        return "k";
    case 41:
        return ";";
    case 42:
        return "\\";
    case 43:
        return ",";
    case 44:
        return "/";
    case 45:
        return "n";
    case 46:
        return "m";
    case 47:
        return ".";
    case 48:
        return "tab";
    case 49:
        return "space";
    case 50:
        return "`";
    case 51:
        return "backspace";
    case 53:
        return "escape";
    case 76:
        return "enter";
    case 114:
        return "insert";
    case 115:
        return "home";
    case 116:
        return "page up";
    case 117:
        return "delete";
    case 119:
        return "end";
    case 121:
        return "page down";
    case 123:
        return "left arrow";
    case 124:
        return "right arrow";
    case 125:
        return "down arrow";
    case 126:
        return "up arrow";
    case 122:
        return "f1";
    case 120:
        return "f2";
    case 99:
        return "f3";
    case 118:
        return "f4";
    case 96:
        return "f5";
    case 97:
        return "f6";
    case 98:
        return "f7";
    case 100:
        return "f8";
    case 101:
        return "f9";
    case 109:
        return "f10";
    case 103:
        return "f11";
    case 111:
        return "f12";
    default:
        return nullptr;
    }
}

static bool textKeyForCode(unsigned short code, TextKey &out) {
    switch (code) {
    case 123:
        out = TextKey::Left;
        return true;
    case 124:
        out = TextKey::Right;
        return true;
    case 126:
        out = TextKey::Up;
        return true;
    case 125:
        out = TextKey::Down;
        return true;
    case 115:
        out = TextKey::Home;
        return true;
    case 119:
        out = TextKey::End;
        return true;
    case 51:
        out = TextKey::Backspace;
        return true;
    case 117:
        out = TextKey::Delete;
        return true;
    case 36:
    case 76:
        out = TextKey::Enter;
        return true;
    case 53:
        out = TextKey::Escape;
        return true;
    case 48:
        out = TextKey::Tab;
        return true;
    case 0:
        out = TextKey::A;
        return true;
    case 8:
        out = TextKey::C;
        return true;
    case 9:
        out = TextKey::V;
        return true;
    case 7:
        out = TextKey::X;
        return true;
    default:
        return false;
    }
}

@implementation SECocoaView

- (instancetype)initWithFrame:(NSRect)frame openGL:(BOOL)openGL {
    self = [super initWithFrame:frame];
    if (self) {
        _usesOpenGL = openGL;
        if (openGL) {
            // NSOpenGLContext attaches to a plain (non layer-backed) view.
            self.wantsBestResolutionOpenGLSurface = YES;
        } else {
            self.wantsLayer = YES;
            self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        }
#ifdef SE_FILE_DROP
        [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
#endif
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
    if (_usesOpenGL) {
        if (_glContext) [_glContext update];
        return;
    }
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

#ifdef SE_FILE_DROP
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSArray<NSURL *> *urls = [sender.draggingPasteboard readObjectsForClasses:@[ NSURL.class ]
                                                                      options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    if (urls.count == 0 || !OS::pendingOpenFile.empty()) return NO;
    OS::pendingOpenFile = urls.firstObject.path.UTF8String;
    return YES;
}
#endif

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    return YES;
}

- (void)keyDown:(NSEvent *)event {
    CocoaInputState &state = cocoaInputState();
    if (const char *name = keyNameForCode(event.keyCode)) state.heldKeys.insert(name);

    if (!state.textInputActive) return;

    if (Input::textEditorActive) {
        const NSEventModifierFlags flags = event.modifierFlags;
        const bool command = (flags & NSEventModifierFlagCommand) != 0;
        const bool option = (flags & NSEventModifierFlagOption) != 0;

        TextKey key;
        if (textKeyForCode(event.keyCode, key)) {
            const bool isLetterKey = key == TextKey::A || key == TextKey::C || key == TextKey::V || key == TextKey::X;
            if (!isLetterKey || command) {
                Input::sendTextKey(key, ((flags & NSEventModifierFlagShift) ? TextMod::Shift : 0) | (command ? TextMod::Shortcut : 0) | (option ? TextMod::Word : 0));
                return;
            }
        }
        if (command || (flags & NSEventModifierFlagControl)) return;

        NSString *typed = event.characters;
        for (NSUInteger i = 0; i < typed.length; i++) {
            const unichar c = [typed characterAtIndex:i];
            if (c < 0x20 || c == 0x7f || (c >= 0xF700 && c <= 0xF8FF)) return;
        }
        if (typed.length > 0) Input::sendTypedText(typed.UTF8String);
        return;
    }

    if (event.modifierFlags & NSEventModifierFlagCommand) {
        if ([event.charactersIgnoringModifiers isEqualToString:@"v"]) {
            NSString *clipboard = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
            if (clipboard) {
                std::string pasted = clipboard.UTF8String;
                pasted.erase(std::remove(pasted.begin(), pasted.end(), '\r'), pasted.end());
                pasted.erase(std::remove(pasted.begin(), pasted.end(), '\n'), pasted.end());
                Input::inputText += pasted;
            }
        }
        return;
    }

    switch (event.keyCode) {
    case 36: // return
    case 76: // keypad enter
    case 53: // escape
        state.textInputActive = false;
        return;
    case 51: // backspace
        utf8::eraseLast(Input::inputText, 1);
        return;
    default:
        break;
    }

    if (event.modifierFlags & NSEventModifierFlagControl) return;

    NSString *typed = event.characters;
    for (NSUInteger i = 0; i < typed.length; i++) {
        const unichar c = [typed characterAtIndex:i];
        if (c < 0x20 || c == 0x7f || (c >= 0xF700 && c <= 0xF8FF)) return;
    }
    if (typed.length > 0) Input::inputText += typed.UTF8String;
}

- (void)keyUp:(NSEvent *)event {
    if (const char *name = keyNameForCode(event.keyCode)) cocoaInputState().heldKeys.erase(name);
}

- (void)flagsChanged:(NSEvent *)event {
    NSEventModifierFlags mask = 0;
    const char *name = nullptr;
    switch (event.keyCode) {
    case 56:
    case 60:
        mask = NSEventModifierFlagShift;
        name = "shift";
        break;
    case 59:
    case 62:
        mask = NSEventModifierFlagControl;
        name = "control";
        break;
    case 58:
    case 61:
        mask = NSEventModifierFlagOption;
        name = "alt";
        break;
    case 57:
        mask = NSEventModifierFlagCapsLock;
        name = "caps lock";
        break;
    default:
        return;
    }

    CocoaInputState &state = cocoaInputState();
    if (event.modifierFlags & mask) state.heldKeys.insert(name);
    else state.heldKeys.erase(name);
}

- (void)mouseDown:(NSEvent *)event {
    cocoaInputState().leftDown = true;
}

- (void)mouseUp:(NSEvent *)event {
    cocoaInputState().leftDown = false;
}

- (void)rightMouseDown:(NSEvent *)event {
    cocoaInputState().rightDown = true;
}

- (void)rightMouseUp:(NSEvent *)event {
    cocoaInputState().rightDown = false;
}

- (void)otherMouseDown:(NSEvent *)event {
    if (event.buttonNumber == 2) cocoaInputState().middleDown = true;
}

- (void)otherMouseUp:(NSEvent *)event {
    if (event.buttonNumber == 2) cocoaInputState().middleDown = false;
}

- (void)scrollWheel:(NSEvent *)event {
    CocoaInputState &state = cocoaInputState();
    if (event.hasPreciseScrollingDeltas) {
        const float lines = static_cast<float>(event.scrollingDeltaY) / 10.0f;
        Input::mouseScrollPrecise += lines;
        state.scrollRemainder += lines;
        const int whole = static_cast<int>(state.scrollRemainder);
        Input::mouseScrollDelta += whole;
        state.scrollRemainder -= static_cast<float>(whole);
    } else {
        const float lines = static_cast<float>(event.scrollingDeltaY);
        Input::mouseScrollPrecise += lines;
        Input::mouseScrollDelta += static_cast<int>(std::lround(lines));
    }
}

@end

@interface SECocoaDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate>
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

#ifdef SE_FILE_DROP
- (void)application:(NSApplication *)application openURLs:(NSArray<NSURL *> *)urls {
    for (NSURL *url in urls) {
        if (!url.isFileURL || !url.path) continue;
        if (OS::pendingOpenFile.empty()) OS::pendingOpenFile = url.path.UTF8String;
        break;
    }
}
#endif

- (void)windowDidResize:(NSNotification *)notification {
    if (_owner) _owner->handleResizeNotification();
}

- (void)windowDidChangeBackingProperties:(NSNotification *)notification {
    if (_owner) _owner->markResized();
}

- (void)windowDidResignKey:(NSNotification *)notification {
    cocoaInputState().releaseAll();
}

- (void)windowDidEndLiveResize:(NSNotification *)notification {
    if (_owner) _owner->markResized();
}

@end

struct WindowCocoa::Impl {
    NSOpenGLContext *glContext = nil;
    NSWindow *window = nil;
    SECocoaView *view = nil;
    SECocoaDelegate *delegate = nil;
};

static void setupApplication(SECocoaDelegate *delegate) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSWindow.allowsAutomaticWindowTabbing = NO;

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

        NSMenuItem *viewItem = [[NSMenuItem alloc] init];
        [menuBar addItem:viewItem];
        NSMenu *viewMenu = [[NSMenu alloc] initWithTitle:@"View"];
        NSMenuItem *fullScreenItem = [[NSMenuItem alloc] initWithTitle:@"Enter Full Screen"
                                                                action:@selector(toggleFullScreen:)
                                                         keyEquivalent:@"f"];
        fullScreenItem.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagControl;
        [viewMenu addItem:fullScreenItem];
        [viewItem setSubmenu:viewMenu];

        [NSApp setMainMenu:menuBar];
    }

    [NSApp setDelegate:delegate];
    [NSApp finishLaunching];
}

WindowCocoa::WindowCocoa(int w, int h, const std::string &title) {
    Input::setGlobalInputDevice(new InputDevice_Cocoa);
    Input::textEventsNative = true;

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
        impl->window.collectionBehavior |= NSWindowCollectionBehaviorFullScreenPrimary;

        const bool useGL = Render::currentRenderer == Renderers::OpenGLCore;
        impl->view = [[SECocoaView alloc] initWithFrame:contentRect openGL:useGL];
        impl->window.contentView = impl->view;

        if (useGL) {
            const NSOpenGLPixelFormatAttribute attrs[] = {
                NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersion4_1Core,
                NSOpenGLPFADoubleBuffer,
                NSOpenGLPFAColorSize, 24,
                NSOpenGLPFAAlphaSize, 8,
                NSOpenGLPFAAccelerated,
                0};
            NSOpenGLPixelFormat *format = [[NSOpenGLPixelFormat alloc] initWithAttributes:attrs];
            if (!format) {
                error = "Failed to create an OpenGL 4.1 core pixel format";
                return;
            }
            impl->glContext = [[NSOpenGLContext alloc] initWithFormat:format shareContext:nil];
            if (!impl->glContext) {
                error = "Failed to create an OpenGL context";
                return;
            }
            GLint swapInterval = 1;
            [impl->glContext setValues:&swapInterval forParameter:NSOpenGLContextParameterSwapInterval];
            impl->view.glContext = impl->glContext;
            [impl->glContext setView:impl->view];
            [impl->glContext makeCurrentContext];
        }

        [impl->window center];
        [impl->window makeKeyAndOrderFront:nil];
        [impl->window makeFirstResponder:impl->view];

        if (@available(macOS 14.0, *)) {
            [NSApp activate];
        } else {
            [NSApp activateIgnoringOtherApps:YES];
        }

        if (!useGL && ![impl->view.layer isKindOfClass:[CAMetalLayer class]]) {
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
        if (impl->glContext) {
            [NSOpenGLContext clearCurrentContext];
            [impl->glContext clearDrawable];
            impl->view.glContext = nil;
            impl->glContext = nil;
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

    Input::mouseScrollDelta = 0;
    Input::mouseScrollPrecise = 0.0f;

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

        applyPendingResize();
    }
}

void WindowCocoa::waitForEvents(double seconds) {
    if (!impl || cleanedUp || seconds <= 0.0) return;

    @autoreleasepool {
        NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
        if (event) [NSApp sendEvent:event];
    }
}

void WindowCocoa::applyPendingResize() {
    if (!resizePending) return;
    resizePending = false;

    const NSRect backing = [impl->view convertRectToBacking:impl->view.bounds];
    pixelDensity = static_cast<float>(impl->window.backingScaleFactor);
    resize(static_cast<int>(backing.size.width), static_cast<int>(backing.size.height));
}

void WindowCocoa::handleResizeNotification() {
    resizePending = true;
    if (!impl || cleanedUp || !impl->window.inLiveResize || !liveResizeHandler || inLiveResizeHandler) return;

    inLiveResizeHandler = true;
    applyPendingResize();
    liveResizeHandler();
    inLiveResizeHandler = false;
}

void WindowCocoa::swapBuffers() {
    if (impl && impl->glContext) [impl->glContext flushBuffer];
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

float WindowCocoa::getRefreshRate() const {
    if (!impl) return 0.0f;
    NSScreen *screen = impl->window.screen ?: NSScreen.mainScreen;
    if (!screen) return 0.0f;
    if (@available(macOS 12.0, *)) return static_cast<float>(screen.maximumFramesPerSecond);
    return 0.0f;
}

void *WindowCocoa::getHandle() {
    return impl ? (__bridge void *)impl->window : nullptr;
}

void *WindowCocoa::getMetalLayer() {
    return impl && impl->view ? (__bridge void *)impl->view.layer : nullptr;
}

void WindowCocoa::getMousePosition(int &x, int &y) const {
    x = 0;
    y = 0;
    if (!impl || !impl->window || !impl->view) return;

    const NSPoint inView = [impl->view convertPoint:impl->window.mouseLocationOutsideOfEventStream fromView:nil];
    const NSPoint backing = [impl->view convertPointToBacking:inView];
    const NSRect backingBounds = [impl->view convertRectToBacking:impl->view.bounds];
    x = static_cast<int>(backing.x);
    y = static_cast<int>(backingBounds.size.height - backing.y);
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

static CAMetalLayer *metalLayerOf(SECocoaView *view) {
    if (!view || view.usesOpenGL) return nil;
    CALayer *layer = view.layer;
    return [layer isKindOfClass:[CAMetalLayer class]] ? (CAMetalLayer *)layer : nil;
}

void WindowCocoa::setVsync(bool enable) {
    vsyncEnabled = enable;
    if (!impl) return;

    if (impl->glContext) {
        GLint interval = enable ? 1 : 0;
        [impl->glContext setValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
        return;
    }
    if (CAMetalLayer *layer = metalLayerOf(impl->view))
        layer.displaySyncEnabled = enable ? YES : NO;
}

bool WindowCocoa::getVsync() const {
    if (impl && impl->glContext) {
        GLint interval = 0;
        [impl->glContext getValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
        return interval != 0;
    }
    if (impl) {
        if (CAMetalLayer *layer = metalLayerOf(impl->view))
            return layer.displaySyncEnabled;
    }
    return vsyncEnabled;
}

bool WindowCocoa::canOpenURL() const {
    return true;
}

bool WindowCocoa::openURL(const std::string &url) {
    if (url.empty()) return false;
    @autoreleasepool {
        NSURL *nsURL = [NSURL URLWithString:toNSString(url)];
        if (!nsURL) return false;
        return [[NSWorkspace sharedWorkspace] openURL:nsURL] == YES;
    }
}
