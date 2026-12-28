#import <AppKit/AppKit.h>

// Drive only this app's next context menu, inside AppKit's tracking loop.
// Never synthesize global input or change the system clipboard.
static id observer;
static int32_t result;

void sc_test_expect_menu(int32_t index) {
  NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
  result = 0;
  observer = [center
      addObserverForName:NSMenuDidBeginTrackingNotification
                  object:nil
                   queue:nil
              usingBlock:^(NSNotification *note) {
                NSMenu *menu = note.object;
                [NSNotificationCenter.defaultCenter removeObserver:observer];
                observer = nil;
                NSTimer *timer = [NSTimer
                    timerWithTimeInterval:0.04
                                  repeats:NO
                                    block:^(NSTimer *unused) {
                                      result = -1;
                                      if (index < 0) {
                                        if (menu.numberOfItems > 0)
                                          result = 1;
                                      } else if (index < menu.numberOfItems &&
                                                 [menu itemAtIndex:index]
                                                     .enabled) {
                                        [menu
                                            performActionForItemAtIndex:index];
                                        result = 1;
                                      }
                                      [menu cancelTrackingWithoutAnimation];
                                    }];
                [NSRunLoop.mainRunLoop addTimer:timer
                                        forMode:NSRunLoopCommonModes];
              }];
}

int32_t sc_test_menu_result(void) { return result; }
