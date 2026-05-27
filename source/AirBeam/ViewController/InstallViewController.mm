// Copyright (c) 2025 ChenKS12138

#import "InstallViewController.h"
#include <AppKit/AppKit.h>
#include <Foundation/Foundation.h>
#import <Security/Authorization.h>

#include <string>
#include <vector>

static NSString *const kAirBeamASPPath = @"/Library/Audio/Plug-Ins/HAL/AirBeamASP.driver";
static NSString *const kAirBeamInstallStatusChangedNotification =
    @"AirBeamInstallStatusChangedNotification";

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

// Ask launchd to cycle coreaudiod cleanly. coreaudiod runs in the system
// launchd domain (com.apple.audio.coreaudiod), so kicking it requires root
// — hence the AuthorizationRef.
//
// We intentionally do NOT surface kickstart's exit code as a failure of the
// surrounding install/uninstall:
//   - launchctl returns non-zero if the service is not currently loaded,
//     which is benign — coreaudiod relaunches on next audio demand and will
//     pick up the new bundle then.
//   - If kickstart itself genuinely failed (e.g. user dismissed a follow-up
//     auth prompt), the bundle copy already succeeded; the user can reboot
//     to reload the driver if virtual devices don't appear.
// The output log inside RunPrivilegedTool still records what happened.
static void KickCoreAudiod(AuthorizationRef authRef) {
  const char *kickArgs[] = {"kickstart", "-k", "system/com.apple.audio.coreaudiod", NULL};
  int rc = RunPrivilegedTool(authRef, "/bin/launchctl", kickArgs);
  if (rc != 0) {
    NSLog(@"KickCoreAudiod: launchctl kickstart returned %d (benign if "
          @"coreaudiod was not loaded)",
          rc);
  }
}

@implementation InstallViewController

- (void)installStatusChanged:(NSNotification *)notification {
  [self loadASPStatus];
}

- (void)loadASPStatus {
  NSFileManager *fileManager = [NSFileManager defaultManager];
  BOOL isDirectory;
  BOOL fileExists = [fileManager fileExistsAtPath:kAirBeamASPPath isDirectory:&isDirectory];
  self.isInstalled = fileExists && isDirectory;
}

- (void)viewDidLoad {
  [super viewDidLoad];
  [self setUpView];
  [self updateUI];
}

- (void)setUpView {
  NSStackView *mainHorizontalStackView = [[NSStackView alloc]
      initWithFrame:NSMakeRect(20, self.view.bounds.size.height - 80, 300, 60)];
  mainHorizontalStackView.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  mainHorizontalStackView.spacing = 8;
  mainHorizontalStackView.alignment = NSLayoutAttributeTop;
  [self.view addSubview:mainHorizontalStackView];
  mainHorizontalStackView.translatesAutoresizingMaskIntoConstraints = NO;
  [NSLayoutConstraint activateConstraints:@[
    [mainHorizontalStackView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor
                                                          constant:20],
    [mainHorizontalStackView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor
                                                           constant:-20],
    [mainHorizontalStackView.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:20]
  ]];

  NSTextField *extensionsLabel = [[NSTextField alloc] initWithFrame:NSZeroRect];
  extensionsLabel.stringValue = @"Status:";
  extensionsLabel.editable = NO;
  extensionsLabel.selectable = NO;
  extensionsLabel.bordered = NO;
  extensionsLabel.backgroundColor = [NSColor clearColor];
  [mainHorizontalStackView addArrangedSubview:extensionsLabel];

  NSStackView *rightVerticalStackView = [[NSStackView alloc] init];
  rightVerticalStackView.orientation = NSUserInterfaceLayoutOrientationVertical;
  rightVerticalStackView.spacing = 8;
  rightVerticalStackView.alignment = NSLayoutAttributeLeading;
  [mainHorizontalStackView addArrangedSubview:rightVerticalStackView];

  self.statusText = [[NSTextField alloc] initWithFrame:NSZeroRect];
  self.statusText.stringValue = @"Loading...";
  self.statusText.editable = NO;
  self.statusText.selectable = NO;
  self.statusText.bordered = NO;
  self.statusText.backgroundColor = [NSColor clearColor];
  [rightVerticalStackView addArrangedSubview:self.statusText];
  [self updateUI];

  self.actionButton = [[NSButton alloc] initWithFrame:NSZeroRect];
  [self.actionButton setEnabled:false];
  [self.actionButton setTitle:@"Reset"];
  [self.actionButton setBezelStyle:NSBezelStyleRounded];
  [rightVerticalStackView addArrangedSubview:self.actionButton];
}

- (void)updateUI {
  [self loadASPStatus];
  if (self.isInstalled) {
    self.statusText.stringValue = @"🟢 Installed";
    [self.actionButton setTitle:@"Uninstall"];
    [self.actionButton setEnabled:true];
    self.actionButton.target = self;
    [self.actionButton setAction:@selector(onActionBtnClicked)];
  } else {
    self.statusText.stringValue = @"🔴 Not Installed";
    [self.actionButton setTitle:@"Install"];
    [self.actionButton setEnabled:true];
    self.actionButton.target = self;
    [self.actionButton setAction:@selector(onActionBtnClicked)];
  }
}

- (void)onActionBtnClicked {
  BOOL current = self.isInstalled;
  [self loadASPStatus];
  if (current != self.isInstalled) {
    [self updateUI];
    return;
  }

  if (self.isInstalled) {
    // Confirm before uninstalling — the action restarts coreaudiod and
    // interrupts any audio currently routed through the AirBeam virtual
    // devices. Install is not gated this way because it is reversible.
    NSAlert *confirm = [[NSAlert alloc] init];
    [confirm setMessageText:@"Uninstall AirBeam audio driver?"];
    [confirm setInformativeText:@"This will remove the AirBeam virtual HomePod devices from "
                                @"your audio menu and restart coreaudiod. Audio currently "
                                @"routed through AirBeam will be interrupted."];
    [confirm setAlertStyle:NSAlertStyleWarning];
    // Order matters: the first button added becomes the default (Return).
    // Cancel is the safe default to defend against an accidental double-
    // click on the action button immediately after install.
    NSButton *cancelButton = [confirm addButtonWithTitle:@"Cancel"];
    cancelButton.keyEquivalent = @"\033";  // Escape
    NSButton *uninstallButton = [confirm addButtonWithTitle:@"Uninstall"];
    if (@available(macOS 11.0, *)) {
      uninstallButton.hasDestructiveAction = YES;
    }
    NSModalResponse response = [confirm runModal];
    [confirm release];
    if (response != NSAlertSecondButtonReturn) {
      return;
    }
    [self uninstallASP];
  } else {
    [self installASP];
  }
}

- (void)installASP {
  NSError *error = nil;
  if (![self installDriverWithError:&error]) {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Install failed"];
    [alert setInformativeText:[error localizedDescription]];
    [alert setAlertStyle:NSAlertStyleCritical];
    [alert addButtonWithTitle:@"OK"];
    [alert runModal];
    [alert release];
    return;
  }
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
  // regardless of whether we take the user-perm-success path (kickstart
  // only) or the privileged-copy path (cp + kickstart).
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
  dispatch_async(dispatch_get_main_queue(), ^{
    [self loadASPStatus];
    [self updateUI];
  });
  return YES;
}

- (void)uninstallASP {
  NSError *error = nil;
  if (![self uninstallDriverWithError:&error]) {
    NSAlert *alert = [[NSAlert alloc] init];
    [alert setMessageText:@"Uninstall failed"];
    [alert setInformativeText:[error localizedDescription]];
    [alert setAlertStyle:NSAlertStyleCritical];
    [alert addButtonWithTitle:@"OK"];
    [alert runModal];
    [alert release];
    return;
  }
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
  dispatch_async(dispatch_get_main_queue(), ^{
    [self loadASPStatus];
    [self updateUI];
  });
  return YES;
}

- (NSString *)title {
  return @"Install";
}

@end