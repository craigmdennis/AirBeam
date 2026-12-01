// Copyright (c) 2025 ChenKS12138

#import "InstallViewController.h"
#include <AppKit/AppKit.h>
#include <Foundation/Foundation.h>
#import <CoreAudio/CoreAudio.h>
#import <Security/Authorization.h>

#include <string>
#include <vector>

static NSString *const kAirBeamASPPath = @"/Library/Audio/Plug-Ins/HAL/AirBeamASP.driver";

// Run a tool under existing admin auth and return its actual exit code.
//
// AuthorizationExecuteWithPrivileges only reports whether the tool *launched*
// — it does not surface the tool's exit status. The documented workaround is
// to wrap the tool in /bin/sh and have the wrapper print the exit code; we
// then parse it from the returned pipe. The shell string is a constant and
// all user-controllable values (paths) pass through argv positions, so no
// shell-injection vector is introduced.
//
// Returns:
//   0           — tool ran and exited 0
//   tool's $?   — tool ran and exited non-zero
//   -1          — could not parse exit marker (tool likely killed)
//   OSStatus    — AEWP spawn failed (positive non-zero)
static int RunPrivilegedTool(AuthorizationRef authRef, const char *toolPath,
                             const char *const *args) {
  std::vector<const char *> shArgs;
  shArgs.push_back("-c");
  shArgs.push_back("\"$@\"; printf 'AB_EXIT=%d\\n' \"$?\"");
  shArgs.push_back("airbeam-wrapper");  // becomes $0
  shArgs.push_back(toolPath);           // becomes $1, runs as "$@"
  for (size_t i = 0; args[i] != NULL; ++i) shArgs.push_back(args[i]);
  shArgs.push_back(NULL);

  FILE *pipe = NULL;
  OSStatus status = AuthorizationExecuteWithPrivileges(
      authRef, "/bin/sh", kAuthorizationFlagDefaults,
      (char *const *)shArgs.data(), &pipe);
  if (status != errAuthorizationSuccess) {
    return (int)status;
  }

  std::string output;
  if (pipe) {
    char buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
      output.append(buf, n);
    }
    fclose(pipe);
  }

  // The marker is the last "AB_EXIT=N\n" line — using rfind defends against
  // a tool that happens to print "AB_EXIT=" in its own output.
  size_t pos = output.rfind("AB_EXIT=");
  if (pos == std::string::npos) {
    NSLog(@"RunPrivilegedTool: no AB_EXIT marker. Output: %s", output.c_str());
    return -1;
  }
  int exitCode = atoi(output.c_str() + pos + 8);
  if (exitCode != 0) {
    // Tool's stdout/stderr precedes the marker line; surface it for diagnosis
    // (e.g. "/bin/cp: ...: Permission denied"). Without this the caller is
    // blind to *why* the tool failed.
    std::string toolOutput = output.substr(0, pos);
    NSLog(@"RunPrivilegedTool: %s exited %d. Output: %s", toolPath, exitCode,
          toolOutput.c_str());
  }
  return exitCode;
}

// Restarts coreaudiod so it loads, or unloads, the driver. Stopping it as root
// makes launchd start it again at once.
//
// - `launchctl kickstart` is blocked by System Integrity Protection for
//   coreaudiod (exit code 150).
// - `killall` matches only the real user's processes. The privileged tool
//   keeps the real user ID of the person logged in, so it never matches
//   coreaudiod, which runs as _coreaudiod.
// - `pkill` matches by name regardless of owner, and the root effective user
//   ID lets it signal coreaudiod.
//
// A failure here does not fail the install or uninstall, because the bundle
// copy already succeeded. Restarting the Mac then loads the driver.
static void KickCoreAudiod(AuthorizationRef authRef) {
  const char *args[] = {"-x", "coreaudiod", NULL};
  int rc = RunPrivilegedTool(authRef, "/usr/bin/pkill", args);
  if (rc != 0) {
    NSLog(@"KickCoreAudiod: pkill -x coreaudiod returned %d", rc);
  }
}

// Width of the window's content. The height follows from the content.
static const CGFloat kContentWidth = 440;
static NSString *const kSpeakerSuffix = @" (Low Latency)";
static NSString *const kSoundSettingsURL =
    @"x-apple.systempreferences:com.apple.Sound-Settings.extension";

// Names of the output devices that AirBeamASP.driver created, sorted.
static NSArray<NSString *> *AirBeamSpeakerNames() {
  AudioObjectPropertyAddress devicesAddress = {kAudioHardwarePropertyDevices,
                                               kAudioObjectPropertyScopeGlobal,
                                               kAudioObjectPropertyElementMain};
  UInt32 size = 0;
  if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &devicesAddress, 0, NULL, &size) !=
      noErr) {
    return @[];
  }
  std::vector<AudioObjectID> devices(size / sizeof(AudioObjectID));
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &devicesAddress, 0, NULL, &size,
                                 devices.data()) != noErr) {
    return @[];
  }
  NSMutableArray<NSString *> *names = [NSMutableArray array];
  for (AudioObjectID device : devices) {
    AudioObjectPropertyAddress nameAddress = {kAudioObjectPropertyName,
                                              kAudioObjectPropertyScopeGlobal,
                                              kAudioObjectPropertyElementMain};
    CFStringRef name = NULL;
    UInt32 nameSize = sizeof(name);
    if (AudioObjectGetPropertyData(device, &nameAddress, 0, NULL, &nameSize, &name) == noErr &&
        name != NULL) {
      if ([(NSString *)name hasSuffix:kSpeakerSuffix]) [names addObject:(NSString *)name];
      CFRelease(name);
    }
  }
  return [names sortedArrayUsingSelector:@selector(localizedCaseInsensitiveCompare:)];
}

static NSTextField *Label(NSString *text, NSFont *font, NSColor *color) {
  NSTextField *label = [NSTextField wrappingLabelWithString:text];
  label.font = font;
  label.textColor = color;
  label.selectable = NO;
  label.preferredMaxLayoutWidth = kContentWidth - 40;
  return label;
}

@implementation InstallViewController {
  BOOL _installed;
  BOOL _busy;
  NSImageView *_statusIcon;
  NSTextField *_statusLabel;
  NSTextField *_detailLabel;
  NSTextField *_errorLabel;
  NSButton *_primaryButton;
  NSButton *_uninstallButton;
  NSProgressIndicator *_spinner;
}

- (void)loadView {
  self.view = [[[NSView alloc] initWithFrame:NSMakeRect(0, 0, kContentWidth, 200)] autorelease];

  // Header: app icon, name, and one line on what the app does.
  NSImageView *icon = [NSImageView imageViewWithImage:[NSApp applicationIconImage]];
  [icon.widthAnchor constraintEqualToConstant:64].active = YES;
  [icon.heightAnchor constraintEqualToConstant:64].active = YES;
  NSTextField *title = Label(@"AirBeam", [NSFont systemFontOfSize:20 weight:NSFontWeightSemibold],
                             [NSColor labelColor]);
  NSTextField *subtitle =
      Label(@"Low-latency HomePod speakers for your Mac.", [NSFont systemFontOfSize:13],
            [NSColor secondaryLabelColor]);
  NSStackView *titles = [NSStackView stackViewWithViews:@[ title, subtitle ]];
  titles.orientation = NSUserInterfaceLayoutOrientationVertical;
  titles.alignment = NSLayoutAttributeLeading;
  titles.spacing = 2;
  NSStackView *header = [NSStackView stackViewWithViews:@[ icon, titles ]];
  header.alignment = NSLayoutAttributeCenterY;
  header.spacing = 14;

  // Status: a symbol and a short statement.
  _statusIcon = [[[NSImageView alloc] init] autorelease];
  _statusIcon.symbolConfiguration = [NSImageSymbolConfiguration
      configurationWithPointSize:15
                          weight:NSFontWeightRegular];
  _statusLabel = Label(@"", [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold],
                       [NSColor labelColor]);
  NSStackView *statusRow = [NSStackView stackViewWithViews:@[ _statusIcon, _statusLabel ]];
  statusRow.alignment = NSLayoutAttributeCenterY;
  statusRow.spacing = 6;

  _detailLabel = Label(@"", [NSFont systemFontOfSize:13], [NSColor secondaryLabelColor]);
  _errorLabel = Label(@"", [NSFont systemFontOfSize:12], [NSColor systemRedColor]);
  _errorLabel.hidden = YES;

  NSBox *separator = [[[NSBox alloc] init] autorelease];
  separator.boxType = NSBoxSeparator;

  // Buttons: the destructive, rarely used action on the left; the next step
  // on the right as the default button.
  _uninstallButton = [NSButton buttonWithTitle:@"Uninstall…"
                                        target:self
                                        action:@selector(uninstallClicked:)];
  _spinner = [[[NSProgressIndicator alloc] init] autorelease];
  _spinner.style = NSProgressIndicatorStyleSpinning;
  _spinner.controlSize = NSControlSizeSmall;
  _spinner.displayedWhenStopped = NO;
  _primaryButton = [NSButton buttonWithTitle:@"Install"
                                      target:self
                                      action:@selector(primaryClicked:)];
  _primaryButton.keyEquivalent = @"\r";
  NSStackView *buttons = [[[NSStackView alloc] init] autorelease];
  buttons.spacing = 8;
  [buttons addView:_uninstallButton inGravity:NSStackViewGravityLeading];
  [buttons addView:_spinner inGravity:NSStackViewGravityTrailing];
  [buttons addView:_primaryButton inGravity:NSStackViewGravityTrailing];

  NSStackView *content = [NSStackView
      stackViewWithViews:@[ header, statusRow, _detailLabel, _errorLabel, separator, buttons ]];
  content.orientation = NSUserInterfaceLayoutOrientationVertical;
  content.alignment = NSLayoutAttributeLeading;
  content.spacing = 10;
  content.edgeInsets = NSEdgeInsetsMake(20, 20, 20, 20);
  [content setCustomSpacing:20 afterView:header];
  [content setCustomSpacing:16 afterView:_errorLabel];
  [content setCustomSpacing:16 afterView:_detailLabel];
  [content setCustomSpacing:16 afterView:separator];
  content.translatesAutoresizingMaskIntoConstraints = NO;
  [self.view addSubview:content];
  [NSLayoutConstraint activateConstraints:@[
    [content.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
    [content.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    [content.topAnchor constraintEqualToAnchor:self.view.topAnchor],
    [content.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    [self.view.widthAnchor constraintEqualToConstant:kContentWidth],
    [separator.widthAnchor constraintEqualToAnchor:content.widthAnchor constant:-40],
    [buttons.widthAnchor constraintEqualToAnchor:content.widthAnchor constant:-40],
  ]];
}

- (void)viewDidLoad {
  [super viewDidLoad];
  // Refresh when Core Audio's device list changes, which happens when
  // coreaudiod restarts after install or uninstall and when a HomePod joins
  // or leaves the network. The window lives as long as the app, so the
  // listener is never removed.
  __block InstallViewController *controller = self;
  AudioObjectPropertyAddress devicesAddress = {kAudioHardwarePropertyDevices,
                                               kAudioObjectPropertyScopeGlobal,
                                               kAudioObjectPropertyElementMain};
  AudioObjectAddPropertyListenerBlock(kAudioObjectSystemObject, &devicesAddress,
                                      dispatch_get_main_queue(),
                                      ^(UInt32, const AudioObjectPropertyAddress *) {
                                        [controller refresh];
                                      });
  [self refresh];
}

- (void)refresh {
  BOOL isDirectory = NO;
  _installed = [[NSFileManager defaultManager] fileExistsAtPath:kAirBeamASPPath
                                                    isDirectory:&isDirectory] &&
               isDirectory;
  NSArray<NSString *> *speakers = _installed ? AirBeamSpeakerNames() : @[];

  if (_installed) {
    _statusIcon.image = [NSImage imageWithSystemSymbolName:@"checkmark.circle.fill"
                                  accessibilityDescription:@"Installed"];
    _statusIcon.contentTintColor = [NSColor systemGreenColor];
    _statusLabel.stringValue = @"Driver installed";
  } else {
    _statusIcon.image = [NSImage imageWithSystemSymbolName:@"circle.dashed"
                                  accessibilityDescription:@"Not installed"];
    _statusIcon.contentTintColor = [NSColor secondaryLabelColor];
    _statusLabel.stringValue = @"Driver not installed";
  }

  if (!_installed) {
    _detailLabel.stringValue = @"Installing adds a low-latency speaker to Sound settings for "
                               @"each HomePod on your network. macOS asks for your password.";
  } else if (speakers.count == 0) {
    _detailLabel.stringValue = @"No HomePods found yet. Check that the HomePod is on the same "
                               @"network as this Mac. If one still does not appear, restart "
                               @"the Mac.";
  } else {
    _detailLabel.stringValue = [NSString
        stringWithFormat:@"In Control Center, under Sound, choose %@.",
                         speakers.count == 1
                             ? speakers.firstObject
                             : [NSString stringWithFormat:@"one of: %@",
                                                          [speakers componentsJoinedByString:@", "]]];
  }

  _primaryButton.title = _installed ? @"Open Sound Settings" : @"Install";
  _primaryButton.enabled = !_busy;
  _uninstallButton.hidden = !_installed;
  _uninstallButton.enabled = !_busy;
  if (_busy) {
    [_spinner startAnimation:nil];
  } else {
    [_spinner stopAnimation:nil];
  }
}

- (void)primaryClicked:(id)sender {
  if (_installed) {
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:kSoundSettingsURL]];
  } else {
    [self runPrivilegedStep:@"Install failed."
                       work:^BOOL(NSError **error) {
                         return [self installDriverWithError:error];
                       }];
  }
}

- (void)uninstallClicked:(id)sender {
  NSAlert *confirm = [[NSAlert alloc] init];
  confirm.messageText = @"Uninstall AirBeam?";
  confirm.informativeText = @"The low-latency HomePod speakers are removed from Sound settings. "
                            @"Audio playing through them stops.";
  confirm.alertStyle = NSAlertStyleWarning;
  // The first button is the default for Return, so Cancel comes first.
  NSButton *cancelButton = [confirm addButtonWithTitle:@"Cancel"];
  cancelButton.keyEquivalent = @"\033";
  [confirm addButtonWithTitle:@"Uninstall"].hasDestructiveAction = YES;
  NSModalResponse response = [confirm runModal];
  [confirm release];
  if (response != NSAlertSecondButtonReturn) return;
  [self runPrivilegedStep:@"Uninstall failed."
                     work:^BOOL(NSError **error) {
                       return [self uninstallDriverWithError:error];
                     }];
}

// Runs an install or uninstall step off the main thread, with the spinner
// shown and the buttons disabled. A failure shows `failurePrefix` and the
// error's description below the status.
- (void)runPrivilegedStep:(NSString *)failurePrefix work:(BOOL (^)(NSError **))work {
  _busy = YES;
  _errorLabel.hidden = YES;
  [self refresh];
  BOOL (^workCopy)(NSError **) = [[work copy] autorelease];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    NSError *error = nil;
    BOOL ok = workCopy(&error);
    NSString *message =
        ok ? nil
           : [[NSString stringWithFormat:@"%@ %@", failurePrefix,
                                         error.localizedDescription ?: @""] retain];
    dispatch_async(dispatch_get_main_queue(), ^{
      self->_busy = NO;
      if (message) {
        self->_errorLabel.stringValue = message;
        self->_errorLabel.hidden = NO;
        [message release];
      }
      [self refresh];
      // coreaudiod takes a moment to restart and list the new devices. The
      // device-list listener usually catches it; this covers a missed event.
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC),
                     dispatch_get_main_queue(), ^{
                       [self refresh];
                     });
    });
  });
}

- (BOOL)installDriverWithError:(NSError **)error {
  NSBundle *mainBundle = [NSBundle mainBundle];
  NSString *driverPathInBundle = [mainBundle pathForResource:@"AirBeamASP" ofType:@"driver"];

  if (!driverPathInBundle) {
    if (error != NULL) {
      *error = [NSError
          errorWithDomain:NSCocoaErrorDomain
                     code:NSFileNoSuchFileError
                 userInfo:@{NSLocalizedDescriptionKey : @"AirBeamASP.driver not found in bundle."}];
    }
    return NO;
  }

  NSURL *destinationURL = [NSURL fileURLWithPath:kAirBeamASPPath];
  NSFileManager *fileManager = [NSFileManager defaultManager];

  NSURL *destinationDirectoryURL = [destinationURL URLByDeletingLastPathComponent];
  if (![fileManager fileExistsAtPath:[destinationDirectoryURL path] isDirectory:NULL]) {
    NSError *createDirectoryError = nil;
    if (![fileManager createDirectoryAtURL:destinationDirectoryURL
               withIntermediateDirectories:YES
                                attributes:nil
                                     error:&createDirectoryError]) {
      NSLog(@"Error creating destination directory: %@", createDirectoryError);
      if (error != NULL) {
        *error = createDirectoryError;
      }
      return NO;
    }
  }

  // Acquire admin auth up front. AuthorizationCreate itself does not prompt
  // — the system password sheet appears on the first AEWP call. Holding the
  // ref across the whole flow means the user sees at most one prompt
  // regardless of whether we take the user-perm-success path (restart
  // only) or the privileged-copy path (cp + restart).
  AuthorizationRef authorizationRef = NULL;
  OSStatus authStatus = AuthorizationCreate(NULL, kAuthorizationEmptyEnvironment,
                                            kAuthorizationFlagDefaults, &authorizationRef);
  if (authStatus != errAuthorizationSuccess) {
    NSLog(@"Error creating authorization reference: %d", authStatus);
    if (error != NULL) {
      *error = [NSError errorWithDomain:NSOSStatusErrorDomain
                                   code:authStatus
                               userInfo:@{
                                 NSLocalizedDescriptionKey :
                                     @"Failed to obtain administrator authorization."
                               }];
    }
    return NO;
  }

  NSError *copyError = nil;
  BOOL copied = [fileManager copyItemAtPath:driverPathInBundle
                                    toPath:kAirBeamASPPath
                                     error:&copyError];

  if (!copied) {
    NSLog(@"Direct copy failed (%@); falling back to privileged copy.", copyError);

    // /bin/cp with an explicit arg vector — no shell interpretation of paths.
    const char *cpArgs[] = {"-R", [driverPathInBundle UTF8String], [kAirBeamASPPath UTF8String],
                            NULL};
    int cpStatus = RunPrivilegedTool(authorizationRef, "/bin/cp", cpArgs);
    if (cpStatus != 0) {
      NSLog(@"Error executing privileged copy: %d", cpStatus);
      AuthorizationFree(authorizationRef, kAuthorizationFlagDestroyRights);
      if (error != NULL) {
        *error = [NSError errorWithDomain:NSOSStatusErrorDomain
                                     code:cpStatus
                                 userInfo:@{
                                   NSLocalizedDescriptionKey :
                                       @"Failed to copy driver with administrator privileges."
                                 }];
      }
      return NO;
    }
  }

  // Always kick coreaudiod after a successful copy, regardless of which path
  // landed the bundle. Without this, a user with write access to the HAL
  // directory (dev machine, post-chown) gets the new bundle on disk while
  // coreaudiod keeps serving the old cached code until next reboot.
  KickCoreAudiod(authorizationRef);
  AuthorizationFree(authorizationRef, kAuthorizationFlagDestroyRights);

  NSLog(@"AirBeamASP.driver copied successfully to %@", kAirBeamASPPath);
  return YES;
}

- (BOOL)uninstallDriverWithError:(NSError **)error {
  NSFileManager *fileManager = [NSFileManager defaultManager];

  if (![fileManager fileExistsAtPath:kAirBeamASPPath]) {
    if (error != NULL) {
      *error =
          [NSError errorWithDomain:NSCocoaErrorDomain
                              code:NSFileNoSuchFileError
                          userInfo:@{NSLocalizedDescriptionKey : @"AirBeamASP.driver not found."}];
    }
    return NO;
  }

  // Acquire admin auth up front so we can kick coreaudiod after a successful
  // user-permission remove. See installDriverWithError: for the rationale on
  // single-prompt UX.
  AuthorizationRef authorizationRef = NULL;
  OSStatus authStatus = AuthorizationCreate(NULL, kAuthorizationEmptyEnvironment,
                                            kAuthorizationFlagDefaults, &authorizationRef);
  if (authStatus != errAuthorizationSuccess) {
    NSLog(@"Error creating authorization reference: %d", authStatus);
    if (error != NULL) {
      *error = [NSError errorWithDomain:NSOSStatusErrorDomain
                                   code:authStatus
                               userInfo:@{
                                 NSLocalizedDescriptionKey :
                                     @"Failed to obtain administrator authorization."
                               }];
    }
    return NO;
  }

  NSError *removeError = nil;
  BOOL removed = [fileManager removeItemAtPath:kAirBeamASPPath error:&removeError];

  if (!removed) {
    NSLog(@"Direct remove failed (%@); falling back to privileged remove.", removeError);

    const char *rmArgs[] = {"-rf", [kAirBeamASPPath UTF8String], NULL};
    int rmStatus = RunPrivilegedTool(authorizationRef, "/bin/rm", rmArgs);
    if (rmStatus != 0) {
      NSLog(@"Error executing privileged removal: %d", rmStatus);
      AuthorizationFree(authorizationRef, kAuthorizationFlagDestroyRights);
      if (error != NULL) {
        *error = [NSError errorWithDomain:NSOSStatusErrorDomain
                                     code:rmStatus
                                 userInfo:@{
                                   NSLocalizedDescriptionKey :
                                       @"Failed to remove driver with administrator privileges."
                                 }];
      }
      return NO;
    }
  }

  // Always kick coreaudiod after a successful remove so the daemon drops its
  // cached reference to the now-deleted bundle; otherwise the virtual
  // HomePod devices linger in the audio menu until reboot.
  KickCoreAudiod(authorizationRef);
  AuthorizationFree(authorizationRef, kAuthorizationFlagDestroyRights);

  NSLog(@"AirBeamASP.driver removed successfully from %@", kAirBeamASPPath);
  return YES;
}

- (NSString *)title {
  return @"AirBeam";
}

@end