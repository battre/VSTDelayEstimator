/*
 *  Copyright (C) 2026 Dominic Battré
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "KontaktNkiLoader.h"

#if JUCE_MAC

#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <cmath>
#include <vector>

@interface VSTDESyntheticDraggingInfo : NSObject <NSDraggingInfo>
@property (nonatomic, strong) NSWindow*           destWindow;
@property (nonatomic, strong) NSPasteboard*       pasteboard;
@property (nonatomic, assign) NSPoint             dragLocation;
@property (nonatomic, strong) NSURL*              fileURL;
@property (nonatomic, assign) BOOL                animates;
@property (nonatomic, assign) NSDraggingFormation formation;
@property (nonatomic, assign) NSInteger           validItemCount;
@end

@implementation VSTDESyntheticDraggingInfo

- (NSWindow*)draggingDestinationWindow
{
    return self.destWindow;
}

- (NSDragOperation)draggingSourceOperationMask
{
    return NSDragOperationCopy;
}

- (NSPoint)draggingLocation
{
    return self.dragLocation;
}

- (NSPoint)draggedImageLocation
{
    return self.dragLocation;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-implementations"
- (NSImage*)draggedImage
{
    return nil;
}
#pragma clang diagnostic pop

- (NSPasteboard*)draggingPasteboard
{
    return self.pasteboard;
}

- (id)draggingSource
{
    return nil;
}

- (NSInteger)draggingSequenceNumber
{
    return 1;
}

- (void)slideDraggedImageTo:(NSPoint)screenPoint
{
    (void) screenPoint;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-implementations"
- (NSArray<NSString*>*)namesOfPromisedFilesDroppedAtDestination:(NSURL*)dropDestination
{
    (void) dropDestination;
    return @[];
}
#pragma clang diagnostic pop

- (BOOL)animatesToDestination
{
    return self.animates;
}

- (void)setAnimatesToDestination:(BOOL)flag
{
    self.animates = flag;
}

- (NSDraggingFormation)draggingFormation
{
    return self.formation;
}

- (void)setDraggingFormation:(NSDraggingFormation)fmt
{
    self.formation = fmt;
}

- (NSInteger)numberOfValidItemsForDrop
{
    return self.validItemCount;
}

- (void)setNumberOfValidItemsForDrop:(NSInteger)count
{
    self.validItemCount = count;
}

- (NSSpringLoadingHighlight)springLoadingHighlight
{
    return NSSpringLoadingHighlightNone;
}

- (void)resetSpringLoading
{
}

- (void)enumerateDraggingItemsWithOptions:(NSDraggingItemEnumerationOptions)enumOpts
                                  forView:(NSView*)view
                                  classes:(NSArray<Class>*)classArray
                            searchOptions:(NSDictionary<NSPasteboardReadingOptionKey, id>*)searchOptions
                               usingBlock:(void (^)(NSDraggingItem* draggingItem, NSInteger idx, BOOL* stop))block
{
    (void) enumOpts;
    (void) view;
    (void) searchOptions;

    if (self.fileURL == nil || block == nil)
        return;

    if ([classArray containsObject:[NSURL class]])
    {
        NSDraggingItem* item = [[NSDraggingItem alloc] initWithPasteboardWriter:self.fileURL];
        item.draggingFrame   = NSMakeRect (self.dragLocation.x, self.dragLocation.y, 1.0, 1.0);
        BOOL stop = NO;
        block (item, 0, &stop);
    }
}

@end

namespace vstdelayest::hosting
{

namespace
{

void collectCandidateViews (NSView* view, std::vector<NSView*>& out)
{
    if (view == nil || [view isHidden])
        return;

    // Depth-first: children before parents so deepest plugin subviews are tested first.
    for (NSView* sub in [view subviews])
        collectCandidateViews (sub, out);

    out.push_back (view);
}

}  // namespace

bool KontaktNkiLoader::isSyntheticDropSupported() noexcept
{
    return true;
}

bool KontaktNkiLoader::trySyntheticDrop (juce::Component*  editorComponent,
                                         const juce::File& nkiFile)
{
    if (editorComponent == nullptr || ! editorComponent->isShowing() || ! nkiFile.existsAsFile())
        return false;

    auto* peer = editorComponent->getPeer();
    if (peer == nullptr)
        return false;

    @autoreleasepool
    {
        NSView* rootView = (__bridge NSView*) peer->getNativeHandle();
        if (rootView == nil)
            return false;

        NSWindow* window = [rootView window];
        if (window == nil || ! [window isVisible])
            return false;

        NSString* nsPath = [NSString stringWithUTF8String:nkiFile.getFullPathName().toRawUTF8()];
        if (nsPath == nil)
            return false;

        NSURL* fileURL = [NSURL fileURLWithPath:nsPath];
        if (fileURL == nil)
            return false;

        NSPasteboard* pb = [NSPasteboard pasteboardWithUniqueName];
        if (pb == nil)
            return false;

        [pb clearContents];
        [pb writeObjects:@[ fileURL ]];
        [pb setPropertyList:@[ nsPath ] forType:@"NSFilenamesPboardType"];

        const auto editorBoundsInPeer = peer->getComponent().getLocalArea (
            editorComponent, editorComponent->getLocalBounds());
        const BOOL    rootFlipped = [rootView isFlipped];
        const CGFloat rootHeight  = rootView.bounds.size.height;

        std::vector<NSView*> candidates;
        collectCandidateViews (rootView, candidates);

        bool accepted = false;
        for (NSView* view : candidates)
        {
            NSString* className = NSStringFromClass ([view class]);
            if ([className hasPrefix:@"JuceNSView"])
                continue;

            if (! [view respondsToSelector:@selector(draggingEntered:)]
                || ! [view respondsToSelector:@selector(performDragOperation:)])
                continue;

            const NSRect viewBounds = view.bounds;
            if (viewBounds.size.width < 10.0 || viewBounds.size.height < 10.0)
                continue;

            const NSPoint centerInView = NSMakePoint (NSMidX (viewBounds), NSMidY (viewBounds));
            const NSPoint centerInRoot = [view convertPoint:centerInView toView:rootView];
            const CGFloat juceY        = rootFlipped ? centerInRoot.y : (rootHeight - centerInRoot.y);

            if (! editorBoundsInPeer.contains (static_cast<int> (std::lround (centerInRoot.x)),
                                               static_cast<int> (std::lround (juceY))))
                continue;

            const NSPoint dragLocInWindow = [view convertPoint:centerInView toView:nil];

            VSTDESyntheticDraggingInfo* info = [[VSTDESyntheticDraggingInfo alloc] init];
            info.destWindow     = window;
            info.pasteboard     = pb;
            info.dragLocation   = dragLocInWindow;
            info.fileURL        = fileURL;
            info.animates       = NO;
            info.formation      = NSDraggingFormationDefault;
            info.validItemCount = 1;

            id<NSDraggingDestination> dest = (id<NSDraggingDestination>) view;
            const NSDragOperation op = [dest draggingEntered:info];
            if (op == NSDragOperationNone)
                continue;

            if ([dest respondsToSelector:@selector(prepareForDragOperation:)])
            {
                if (! [dest prepareForDragOperation:info])
                {
                    if ([dest respondsToSelector:@selector(draggingExited:)])
                        [dest draggingExited:info];
                    continue;
                }
            }

            // Never drop twice: Kontakt loads asynchronously and may return NO
            // from performDragOperation: even after initiating the load.
            (void) [dest performDragOperation:info];

            if ([dest respondsToSelector:@selector(concludeDragOperation:)])
                [dest concludeDragOperation:info];

            accepted = true;
            break;
        }

        [pb releaseGlobally];
        return accepted;
    }
}

void KontaktNkiLoader::pumpDispatchLoopUntil (int millisecondsToRunFor)
{
    if (millisecondsToRunFor <= 0)
        return;

    const auto endTime = juce::Time::currentTimeMillis() + millisecondsToRunFor;

    for (;;)
    {
        @autoreleasepool
        {
            const auto msRemaining = endTime - juce::Time::currentTimeMillis();
            if (msRemaining <= 0)
                break;

            const double sec = std::min (1.0, static_cast<double> (msRemaining) * 0.001);
            CFRunLoopRunInMode (kCFRunLoopDefaultMode, sec, true);

            if (NSApp != nil)
            {
                while (juce::Time::currentTimeMillis() < endTime)
                {
                    NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                        untilDate:[NSDate distantPast]
                                                           inMode:NSDefaultRunLoopMode
                                                          dequeue:YES];
                    if (event == nil)
                        break;
                    [NSApp sendEvent:event];
                }
            }
        }
    }
}

void KontaktNkiLoader::drainPendingMessages (int maxSources)
{
    @autoreleasepool
    {
        for (int i = 0; i < maxSources; ++i)
        {
            // seconds = 0: handle at most one ready source without waiting.
            if (CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.0, true) != kCFRunLoopRunHandledSource)
                break;
        }
    }
}

}  // namespace vstdelayest::hosting

#endif  // JUCE_MAC
