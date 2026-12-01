// Copyright (c) 2025 ChenKS12138

#import "AppDelegate.h"

#include "ViewController/InstallViewController.h"

static NSString *const kRepositoryURL = @"https://github.com/craigmdennis/AirBeam";
static NSString *const kUpstreamURL = @"https://github.com/ChenKS12138/AirBeam";
static NSString *const kUpstreamSupportURL = @"https://buymeacoffee.com/chenks12138";

@implementation AppDelegate

#pragma mark - Menus

static NSMenuItem *MenuItem(NSString *title, SEL action, NSString *key) {
  return [[[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key] autorelease];
}

// The app has no nib, so it builds the standard menu bar itself.
- (void)setUpMainMenu {
  NSMenu *mainMenu = [[[NSMenu alloc] init] autorelease];

  NSMenu *appMenu = [[[NSMenu alloc] initWithTitle:@"AirBeam"] autorelease];
  NSMenuItem *about = MenuItem(@"About AirBeam", @selector(showAbout:), @"");
  about.target = self;
  [appMenu addItem:about];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItem:MenuItem(@"Hide AirBeam", @selector(hide:), @"h")];
  NSMenuItem *hideOthers = MenuItem(@"Hide Others", @selector(hideOtherApplications:), @"h");
  hideOthers.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
  [appMenu addItem:hideOthers];
  [appMenu addItem:MenuItem(@"Show All", @selector(unhideAllApplications:), @"")];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItem:MenuItem(@"Quit AirBeam", @selector(terminate:), @"q")];
  NSMenuItem *appMenuItem = [[[NSMenuItem alloc] init] autorelease];
  appMenuItem.submenu = appMenu;
  [mainMenu addItem:appMenuItem];

  NSMenu *windowMenu = [[[NSMenu alloc] initWithTitle:@"Window"] autorelease];
  [windowMenu addItem:MenuItem(@"Minimize", @selector(performMiniaturize:), @"m")];
  [windowMenu addItem:MenuItem(@"Close", @selector(performClose:), @"w")];
  NSMenuItem *windowMenuItem = [[[NSMenuItem alloc] init] autorelease];
  windowMenuItem.submenu = windowMenu;
  [mainMenu addItem:windowMenuItem];

  NSApp.mainMenu = mainMenu;
  NSApp.windowsMenu = windowMenu;
}

#pragma mark - About panel

static void AppendLine(NSMutableAttributedString *text, NSString *prefix, NSString *linkTitle,
                       NSString *url) {
  NSMutableParagraphStyle *centered = [[[NSMutableParagraphStyle alloc] init] autorelease];
  centered.alignment = NSTextAlignmentCenter;
  NSDictionary *base = @{
    NSFontAttributeName : [NSFont systemFontOfSize:11],
    NSForegroundColorAttributeName : [NSColor secondaryLabelColor],
    NSParagraphStyleAttributeName : centered,
  };
  if (text.length > 0) {
    [text appendAttributedString:[[[NSAttributedString alloc] initWithString:@"\n"
                                                                  attributes:base] autorelease]];
  }
  [text appendAttributedString:[[[NSAttributedString alloc] initWithString:prefix
                                                                attributes:base] autorelease]];
  NSMutableDictionary *link = [[base mutableCopy] autorelease];
  link[NSLinkAttributeName] = [NSURL URLWithString:url];
  [text appendAttributedString:[[[NSAttributedString alloc] initWithString:linkTitle
                                                                attributes:link] autorelease]];
}

- (void)showAbout:(id)sender {
  NSMutableAttributedString *credits = [[[NSMutableAttributedString alloc] init] autorelease];
  AppendLine(credits, @"", @"github.com/craigmdennis/AirBeam", kRepositoryURL);
  AppendLine(credits, @"Based on ", @"ChenKS12138/AirBeam", kUpstreamURL);
  AppendLine(credits, @"Support the original author: ", @"Buy Me a Coffee", kUpstreamSupportURL);
  [NSApp orderFrontStandardAboutPanelWithOptions:@{NSAboutPanelOptionCredits : credits}];
}

#pragma mark - NSApplicationDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)aNotification {
  [self setUpMainMenu];

  InstallViewController *controller = [[[InstallViewController alloc] init] autorelease];
  self.mainWindow = [NSWindow windowWithContentViewController:controller];
  self.mainWindow.styleMask &= ~NSWindowStyleMaskResizable;
  self.mainWindow.title = @"AirBeam";
  [self.mainWindow center];
  [self.mainWindow makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
  return YES;
}

@end
