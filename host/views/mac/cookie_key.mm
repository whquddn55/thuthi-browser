#include "mac/cookie_key.h"

#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <signal.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace {

NSMutableDictionary* Item() {
  return [@{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : @(kCookieKeyService),
    (__bridge id)kSecAttrAccount : @(kCookieKeyAccount),
  } mutableCopy];
}

NSData* Read() {
  NSMutableDictionary* query = Item();
  query[(__bridge id)kSecReturnData] = @YES;
  CFTypeRef data = nullptr;
  if (SecItemCopyMatching((__bridge CFDictionaryRef)query, &data) !=
      errSecSuccess) {
    return nil;
  }
  return CFBridgingRelease(data);
}

bool Add(NSData* key) {
  NSMutableDictionary* item = Item();
  item[(__bridge id)kSecValueData] = key;
  return SecItemAdd((__bridge CFDictionaryRef)item, nullptr) == errSecSuccess;
}

}  // namespace

void GiveCookieKeyTo(const std::string& program) {
  @autoreleasepool {
    // Never ask here. At worst the next version asks once.
    SecKeychainSetUserInteractionAllowed(false);
    NSData* key = Read();
    if (key.length == 0) return;
    NSTask* task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:@(program.c_str())];
    task.arguments = @[ @(kTakeCookieKeySwitch) ];
    NSPipe* pipe = [NSPipe pipe];
    task.standardInput = pipe;
    signal(SIGPIPE, SIG_IGN);
    if (![task launchAndReturnError:nil]) return;
    [pipe.fileHandleForWriting writeData:key error:nil];
    [pipe.fileHandleForWriting closeAndReturnError:nil];
    [task waitUntilExit];
    // It takes the item away before it adds its own.
    if (!Read() && task.terminationStatus != 0) Add(key);
  }
}

std::string KeyOfOtherBrowser(const std::string& browser) {
  @autoreleasepool {
    NSDictionary* query = @{
      (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
      (__bridge id)kSecAttrService : @((browser + " Safe Storage").c_str()),
      (__bridge id)kSecReturnData : @YES,
    };
    CFTypeRef found = nullptr;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)query, &found) !=
        errSecSuccess) {
      return std::string();
    }
    NSData* data = CFBridgingRelease(found);
    return std::string(static_cast<const char*>(data.bytes), data.length);
  }
}

int TakeCookieKey() {
  @autoreleasepool {
    SecKeychainSetUserInteractionAllowed(false);
    NSData* key = [NSFileHandle.fileHandleWithStandardInput readDataToEndOfFile];
    if (key.length == 0 || key.length > 1024) return 1;
    const OSStatus gone = SecItemDelete((__bridge CFDictionaryRef)Item());
    if (gone != errSecSuccess && gone != errSecItemNotFound) return 1;
    return Add(key) ? 0 : 1;
  }
}
