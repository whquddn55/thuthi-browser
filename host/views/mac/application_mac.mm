#include "mac/application_mac.h"

#import <Cocoa/Cocoa.h>

#include <QString>
#include <QStringList>

#include "include/cef_application_mac.h"
#include "views_window.h"

@interface ThuthiApplication : NSApplication <CefAppProtocol> {
 @private
  BOOL handlingSendEvent_;
}
@end

@implementation ThuthiApplication
- (BOOL)isHandlingSendEvent {
  return handlingSendEvent_;
}

- (void)setHandlingSendEvent:(BOOL)handlingSendEvent {
  handlingSendEvent_ = handlingSendEvent;
}

- (void)sendEvent:(NSEvent*)event {
  CefScopedSendingEvent sendingEventScoper;
  [super sendEvent:event];
}

// The original ends the process at once. This way everything is saved.
- (void)terminate:(id)sender {
  ViewsWindow::quit();
}
@end

@interface ThuthiDelegate : NSObject <NSApplicationDelegate>
- (void)run:(NSMenuItem*)item;
@end

@implementation ThuthiDelegate
- (void)run:(NSMenuItem*)item {
  ViewsWindow::shortcut(
      QString::fromNSString((NSString*)[item representedObject]));
}

// Links from other programs.
- (void)application:(NSApplication*)application
           openURLs:(NSArray<NSURL*>*)urls {
  QStringList list;
  for (NSURL* url in urls) {
    list << QString::fromNSString([url absoluteString]);
  }
  ViewsWindow::relaunch(list, false, false);
}

- (BOOL)applicationShouldHandleReopen:(NSApplication*)application
                    hasVisibleWindows:(BOOL)visible {
  return YES;
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)application {
  return YES;
}
@end

namespace {

ThuthiDelegate* g_delegate = nil;

constexpr NSEventModifierFlags kCommand = NSEventModifierFlagCommand;
constexpr NSEventModifierFlags kShift = kCommand | NSEventModifierFlagShift;
constexpr NSEventModifierFlags kOption = kCommand | NSEventModifierFlagOption;

NSMenu* AddMenu(NSString* title) {
  NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title
                                                action:nil
                                         keyEquivalent:@""];
  NSMenu* menu = [[NSMenu alloc] initWithTitle:title];
  [item setSubmenu:menu];
  [[NSApp mainMenu] addItem:item];
  return menu;
}

// One of the shortcuts of ViewsWindow.
void Add(NSMenu* menu, NSString* title, NSString* name, NSString* key,
         NSEventModifierFlags flags = kCommand) {
  NSMenuItem* item = [menu addItemWithTitle:title
                                     action:@selector(run:)
                              keyEquivalent:key];
  [item setKeyEquivalentModifierMask:flags];
  [item setTarget:g_delegate];
  [item setRepresentedObject:name];
}

// What macOS or the focused view does by itself.
void AddSystem(NSMenu* menu, NSString* title, SEL action, NSString* key,
               NSEventModifierFlags flags = kCommand) {
  NSMenuItem* item = [menu addItemWithTitle:title
                                     action:action
                              keyEquivalent:key];
  [item setKeyEquivalentModifierMask:flags];
}

void Line(NSMenu* menu) {
  [menu addItem:[NSMenuItem separatorItem]];
}

}  // namespace

void StartMacApplication() {
  [ThuthiApplication sharedApplication];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
}

void ShowMacMenu() {
  g_delegate = [[ThuthiDelegate alloc] init];
  [NSApp setDelegate:g_delegate];
  [NSApp setMainMenu:[[NSMenu alloc] initWithTitle:@""]];

  NSMenu* app = AddMenu(@"thuthi-browser");
  Add(app, @"설정…", @"settings", @",");
  Line(app);
  AddSystem(app, @"thuthi-browser 가리기", @selector(hide:), @"h");
  AddSystem(app, @"기타 가리기", @selector(hideOtherApplications:), @"h",
            kOption);
  AddSystem(app, @"모두 보기", @selector(unhideAllApplications:), @"");
  Line(app);
  AddSystem(app, @"thuthi-browser 종료", @selector(terminate:), @"q");

  NSMenu* file = AddMenu(@"파일");
  Add(file, @"새 탭", @"newTab", @"t");
  Add(file, @"새 창", @"newWindow", @"n");
  Add(file, @"새 시크릿 창", @"newPrivateWindow", @"n", kShift);
  Add(file, @"닫은 탭 다시 열기", @"reopenTab", @"t", kShift);
  Line(file);
  Add(file, @"파일 열기…", @"openFile", @"o");
  Add(file, @"페이지 저장", @"savePage", @"s");
  Add(file, @"화면 캡처…", @"capture", @"s", kShift);
  Line(file);
  Add(file, @"탭 닫기", @"closeTab", @"w");
  Add(file, @"창 닫기", @"closeWindow", @"w", kShift);
  Line(file);
  Add(file, @"인쇄…", @"print", @"p");

  NSMenu* edit = AddMenu(@"편집");
  AddSystem(edit, @"실행 취소", @selector(undo:), @"z");
  AddSystem(edit, @"다시 실행", @selector(redo:), @"z", kShift);
  Line(edit);
  AddSystem(edit, @"잘라내기", @selector(cut:), @"x");
  AddSystem(edit, @"복사", @selector(copy:), @"c");
  AddSystem(edit, @"붙여넣기", @selector(paste:), @"v");
  AddSystem(edit, @"서식 없이 붙여넣기", @selector(pasteAndMatchStyle:), @"v",
            kShift);
  AddSystem(edit, @"모두 선택", @selector(selectAll:), @"a");
  Line(edit);
  Add(edit, @"페이지에서 찾기", @"find", @"f");
  Add(edit, @"다음 찾기", @"findNext", @"g");
  Add(edit, @"이전 찾기", @"findPrevious", @"g", kShift);
  Line(edit);
  Add(edit, @"저장된 비밀번호 채우기", @"fillLogin", @"l", kShift);

  NSMenu* view = AddMenu(@"보기");
  Add(view, @"새로 고침", @"reload", @"r");
  Add(view, @"캐시 없이 새로 고침", @"hardReload", @"r", kShift);
  Line(view);
  Add(view, @"확대", @"zoomIn", @"=");
  Add(view, @"축소", @"zoomOut", @"-");
  Add(view, @"실제 크기", @"zoomReset", @"0");
  Line(view);
  Add(view, @"즐겨찾기 막대", @"favoritesBar", @"b", kShift);
  Add(view, @"에이전트 창", @"agents", @"a", kShift);
  Add(view, @"탭 음소거", @"mute", @"m", kOption);
  Add(view, @"전체 화면", @"fullscreen", @"f",
      kCommand | NSEventModifierFlagControl);
  Line(view);
  Add(view, @"페이지 소스 보기", @"viewSource", @"u", kOption);
  Add(view, @"개발자 도구", @"devTools", @"i", kOption);

  NSMenu* go = AddMenu(@"이동");
  Add(go, @"뒤로", @"back", @"[");
  Add(go, @"앞으로", @"forward", @"]");
  Add(go, @"새 탭 페이지", @"home", @"h", kShift);
  Add(go, @"주소 표시줄", @"focusAddress", @"l");
  Line(go);
  Add(go, @"즐겨찾기에 추가", @"favorite", @"d");
  Add(go, @"모든 탭을 즐겨찾기에 추가", @"favoriteAll", @"d", kShift);
  Add(go, @"즐겨찾기", @"favorites", @"o", kShift);
  Add(go, @"기록", @"history", @"y");
  Add(go, @"다운로드", @"downloads", @"j");

  NSMenu* window = AddMenu(@"윈도우");
  AddSystem(window, @"최소화", @selector(performMiniaturize:), @"m");
  Line(window);
  Add(window, @"다음 탭", @"nextTab", @"]", kShift);
  Add(window, @"이전 탭", @"previousTab", @"[", kShift);
  Add(window, @"탭 검색", @"tabSearch", @"e", kShift);
  for (int i = 1; i <= 8; ++i) {
    Add(window, [NSString stringWithFormat:@"탭 %d", i],
        [NSString stringWithFormat:@"tab%d", i],
        [NSString stringWithFormat:@"%d", i]);
  }
  Add(window, @"마지막 탭", @"lastTab", @"9");
  [NSApp setWindowsMenu:window];

  [NSApp activateIgnoringOtherApps:YES];
}
