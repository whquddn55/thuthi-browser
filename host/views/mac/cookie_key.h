#pragma once

#include <string>

// The key of the cookies is in the keychain, like that of every Chromium
// browser. Of a program that Apple did not certify, the keychain only knows the
// exact build that put it there. Any later one would have the user type the
// password of the Mac, after every single update. So the running version hands
// the key on: the next one puts it into the keychain itself, and is known.

// The name of the item. Ours alone: the default one is shared by all programs
// with this engine, which are strangers to each other for the keychain.
constexpr char kCookieKeyService[] = "thuthi-browser Safe Storage";
constexpr char kCookieKeyAccount[] = "thuthi-browser";
constexpr char kTakeCookieKeySwitch[] = "--take-cookie-key";

// In the running version. |program| is the executable of the next one.
void GiveCookieKeyTo(const std::string& program);

// The password that "Microsoft Edge", say, keeps in the keychain for its cookies
// and passwords, or nothing. macOS asks the user whether we may have it.
std::string KeyOfOtherBrowser(const std::string& browser);

// In the next one, started with the switch above. The exit code.
int TakeCookieKey();
