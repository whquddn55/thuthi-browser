# thuthi-browser

경량 크로스플랫폼 커스텀 브라우저. Chromium(CEF 158) 엔진 위에 CEF Views 창 셸과
HTML/CSS 크롬 UI, 자체 에이전트/CDP 계층을 얹는다. 확장 없이 parallel-browser 데몬/CLI와 연동한다.

## 핵심 불변식

- **브라우저는 TCP 포트를 열지 않는다.** 제어와 CDP 모두 `QLocalServer` 유닉스 소켓 /
  Windows named pipe만 쓴다. CEF `remote_debugging_port = 0`.
  - Linux/macOS: `/tmp/thuthi-browser-control-<uid>`, `/tmp/thuthi-browser-cdp-<uid>`
  - Windows: `\\.\pipe\thuthi-browser-control`, `\\.\pipe\thuthi-browser-cdp`
- **크래시 격리 기본 유지.** 멀티프로세스가 기본이다. `single-process`/`no-zygote`는
  `CB_SINGLE_PROCESS=1` 실험용 옵션으로만 두고 기본값으로 쓰지 않는다.
- **GPU 가속 기본 켬.** `CB_DISABLE_GPU=1`은 GPU 없는 서버/디버깅용 옵션이다.
- 이름은 전부 `thuthi-browser` / `thuthi_browser_*` / QML 모듈 `ThuthiBrowser`다.
- 크로스플랫폼 기준 에디션은 `host/views`다. `host/app`(QML OSR)과 `host/poc`은 리눅스 전용 프로토타입.

## 빌드

```bash
# 해당 플랫폼 CEF minimal 배포판 받기 (linux64/macosx64/macosarm64/windows64/windows32)
scripts/fetch-cef.sh linux64

cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DUSE_SANDBOX=OFF
ninja -C build thuthi_browser_views
# 리눅스 전용 QML 에디션: ninja -C build thuthi_browser_app

# 리눅스: libcef.so 디버그 정보 제거(1.4GB → ~461MB)
scripts/strip-runtime.sh
```

- 요구: CMake 3.21+, Ninja, C++20 컴파일러, Qt6 Core/Network (QML 에디션은 Gui/Qml/Quick 추가).
- 리눅스 출력: `build/host/poc/Release/thuthi_browser_views` (런타임 파일 공유 폴더)
- Windows: `build/host/views/Release/thuthi_browser_views.exe` + CEF DLL/리소스
- macOS: `build/host/views/Release/thuthi_browser_views.app` (Helper 앱 5종 포함)
- `third_party/cef/`와 `build/`는 git에 넣지 않는다.

## 구조

- `host/views/` — 크로스플랫폼 CEF Views 에디션 (Qt Core/Network만 링크, GUI 없음)
  - **UI 구조**: Edge와 같은 둥근 탭/툴바/주소창은 CEF Views 위젯으로 못 그려서, 크롬 UI 전체를
    `CefBrowserView`에 로드한 HTML/CSS/JS(`thb://chrome/chrome.html`)로 렌더링한다.
    창 껍데기(CEF Views)는 오른쪽 세로 박스 `[chrome 뷰(상단 86px 또는 툴바 46px)] + [콘텐츠 패널]`
    이고 왼쪽 세로 탭 모드에서는 루트 가로 박스 앞에 사이드바 크롬 뷰(224px)를 붙인다.
  - `main.cpp`: `QCoreApplication`, `external_message_pump`, 16ms `QTimer`로 `CefDoMessageLoopWork()`,
    `ControlServer`/`CdpServer`/`thb://` 스킴 핸들러 시작. Windows는 `wWinMain`.
    서브프로세스에도 `BrowserApp`을 넘겨 `OnRegisterCustomSchemes`가 모든 프로세스에서 돌게 한다.
  - `views_window.*`: `CefWindowDelegate` 창 껍데기. 콘텐츠 `CefBrowserView`를 `content_`에 붙이고
    비활성 탭은 `SetVisible(false)`. 레이아웃 전환 시 크롬 `CefBrowserView`만 다시 만든다(콘텐츠는 재부착 안 함).
    `thb://chrome/api/state`·`/api/action` 요청을 UI 스레드에서 처리해 탭/그룹/레이아웃/창 제어,
    즐겨찾기·방문 기록·작업 공간·설정·다운로드 상태 제공.
    메뉴/패널은 `CefWindow::AddOverlayView(CEF_DOCKING_MODE_CUSTOM)`로 `thb://chrome/popup.html?type=...`를
    띄우고, 팝업이 내용 높이를 보고하면 `resizeOverlay`로 오버레이 높이를 맞춘다.
    사용자 UI 데이터는 `profile-app/thuthi-ui.json`(즐겨찾기·기록·작업 공간·설정)에 저장한다.
    탭을 닫을 때는 `tabWillClose`에서 `CefBrowserView`를 부모에서 뗀 뒤 `CloseBrowser`한다.
  - `chrome_ui.*`: `thb://chrome/*` 리소스 핸들러(HTML은 임베드 자산, API는 `CefPostTask(TID_UI)`로
    UI 스레드에 동기 위임), 크롬 UI용 `ChromeUiView`(CefClient/CefLifeSpanHandler/CefBrowserViewDelegate,
    preferred size로 상단 86 / 툴바 46 / 사이드바 224 지정, 커스텀 URL로 오버레이 `popup.html`도 로드).
    IO 스레드에서 모델·창을 직접 만지지 않는다.
  - `window_util.*`: Linux X11에서 `_MOTIF_WM_HINTS`로 WM 장식을 끄고(Edge처럼 자체 타이틀바)
    HTML 타이틀바 드래그용 `XMoveWindow` 이동을 제공. 다른 OS는 no-op.
  - `ui/chrome/chrome.html`: Edge 스타일 라이트 크롬 UI(탭 스트립·그룹 칩·툴바·주소창·메뉴·
    창 컨트롤·세로 탭 사이드바). 폴링으로 `/api/state`를 읽고 동작은 `/api/action`으로 보낸다.
    탭/그룹 우클릭 메뉴, 탭 드래그 재정렬, 오버레이 바깥 클릭·Esc 닫기, 단축키 지원.
  - `ui/chrome/popup.html`: 오버레이 메뉴/패널(기본 메뉴, 탭/그룹 컨텍스트 메뉴, 즐겨찾기,
    기록, 작업 공간, 다운로드, 확장 프로그램, 페이지 정보, 인쇄). 내용 높이에 맞춰 오버레이 크기를 조정한다.
    MS 계정 인증·Copilot Chat은 의도적으로 없음. 확장 프로그램은 CEF minimal에 확장 로딩 API가 없어 안내만 표시한다.
  - 페이지 내 찾기(Ctrl+F)는 오버레이가 아니라 활성 탭 문서에 shadow DOM 위젯을 주입한다
    (`ViewsWindow::openFindInPage` / `kFindInPageJs`). 매치 하이라이트·개수·다음/이전·Esc 닫기를 페이지
    안에서 처리하고 포커스는 콘텐츠 `CefBrowserView`로 넘긴다. 인쇄(Ctrl+P)는 패널에서 `PrintToPDF`로 저장한다.
  - `ui/chrome/newtab.html`·`ui/chrome/settings.html`: 새 탭 페이지, 내부 `thb://chrome/settings.html`
    설정 페이지(탭 레이아웃·새 탭 페이지·검색 엔진 — 실제 `setSetting` 동작).
  - `scripts/embed-assets.py`가 위 HTML들을 C++ 헤더로 임베드한다.
  - `browser_tab.*`: 탭 1개. `CefBrowserView` 생성, DevTools 옵저버 등록, 탭 메타(URL/제목/loading/favicon), `groupId`.
    단축키(Ctrl+T/W/L/R/F/P, F5, F11, Alt+←/→), 다운로드는 `~/Downloads`에 저장하고 목록을 모델에 올린다
    (`CefDownloadHandler`). `CefPrintHandler`로 `PrintToPDF` 종이 크기를 제공하고 PDF는 `~/Downloads`에 저장한다.
    **QObject가 수명을 소유**하므로 `AddRef`/`Release` 수동 구현(`delete this` 금지).
  - `browser_tabs.*`: 탭 목록/활성 인덱스/탭 그룹(`TabGroup`: id/제목/색/접힘)/탭 스트립 위치(`top`/`left`) 상태와 시그널.
    그룹 API: `createGroup`, `setGroupTitle/Color/Collapsed`, `closeGroup`, `ungroupGroup`, `setTabGroup`.
  - `control_server.*`: 유닉스 소켓 HTTP API. `GET/POST /tabs`, `/tabs/activate`, `/tabs/close`, `/tabs/move`, `/navigate`,
    `GET/POST /groups`, `/groups/update`, `/groups/close`, `/groups/ungroup`, `/tabs/group`,
    `GET /settings`, `POST /settings/tabs-position` (`top`|`left`).
  - `scripts/thuthi-browser.mjs`: 제어 소켓 CLI. `tabs`, `open`, `activate`, `close`, `move`, `navigate`,
    `groups`, `group create|update|collapse|close|ungroup|tab`, `layout [top|left]`.
  - `cdp_server.*`: 유닉스 소켓 위 자체 WebSocket + CDP 서버.
    - 세션 명령은 `CefBrowserHost::ExecuteDevToolsMethod(0, ...)` + `CefDevToolsMessageObserver`로 전달.
    - `Runtime.enable` 전에 `Runtime.disable`을 먼저 호출(재접속 시 기본 컨텍스트 replay 보장).
    - `Target.createTarget` → 호스트 탭 생성, `Target.closeTarget` → 탭 닫기.
    - `Target.attachedToTarget`을 `createTarget` 응답보다 먼저 보낸다.
  - `app.*`: `CefApp`/`CefBrowserProcessHandler`. `OnBeforeCommandLineProcessing`에서 안전한 플래그만 추가.
- `host/app/` — 리눅스 QML OSR 에디션 (`thuthi_browser_app`). Qt Quick 소프트웨어 scene graph,
  `CefRenderHandler` OSR, `CB_TAB_DISCARD_MS`(기본 60초) 백그라운드 탭 discard 동작.
  - QML은 창 생성 전 `qputenv("QT_QUICK_BACKEND", "software")` (기본값).
- `scripts/pb-bridge.mjs` — parallel-browser 확장 역할을 대신하는 브리지.
  - parallel-browser 릴레이(`ws://127.0.0.1:9333/ext`, `PB_RELAY_URL`)에 붙고, 브라우저 CDP 소켓에 CDP 클라이언트로 접속.
  - 세션을 네이티브 탭 그룹으로 매핑(제어 API로 그룹 생성·탭 배정·제목/색 동기화, `group.collapse` → 그룹 접기).
  - **tabId는 숫자**여야 한다(데몬이 `Number(tabId)`로 녹화 키를 만든다). `tabToTarget`/`targetToTab` 매핑 유지.
  - `Page.startScreencast`/`Page.stopScreencast`는 CEF가 메서드 결과를 주지 않으므로 기다리지 않고 `{}` 응답.
  - CDP 이벤트는 `cdp.event`로 중계(녹화 `Page.screencastFrame` 포함).
- `scripts/fetch-cef.sh <platform>` — CEF minimal 배포판 다운로드/압축 해제.
- `scripts/poc-cdp.mjs` — Playwright `connectOverCDP('ws+unix://...')` 점검.
- `.github/workflows/build.yml` — Linux/Windows/macOS(x64·arm64) 빌드·패키징.

## 주의사항

- `main` 진입점에는 `NO_STACK_PROTECTOR`를 둔다(서브프로세스 stack smashing 방지).
- CEF `IMPLEMENT_REFCOUNTING`을 QObject와 같이 쓰지 않는다. Release에서 `delete this`가 실행돼 댕글링이 생긴다.
- Views 에디션의 백그라운드 탭 discard는 현재 비활성화 상태다. 숨긴 `CefBrowserView`를 닫으면 창이 닫히거나
  `CloseBrowser`가 끝나지 않는 CEF Views 생명주기 문제가 있어, 고치기 전에는 되살리지 않는다.
- `thb://chrome`은 내부 전용 커스텀 스킴이다(TCP 포트 아님). `CefRegisterSchemeHandlerFactory` 호출 전에
  모든 프로세스에서 `OnRegisterCustomSchemes`로 `STANDARD|SECURE|DISPLAY_ISOLATED|CORS_ENABLED|FETCH_ENABLED`를
  등록해야 한다. 리소스 응답은 `SetMimeType("text/html")`로 주고 `Content-Type` 헤더를 중복 지정하지 않는다.
- 크롬 HTML 페이지의 `/api/*` 요청은 IO 스레드에서 오므로 `ChromeUiView` 관련 모델/창 조작은 반드시
  `RunOnUiThreadSync`로 UI 스레드에서 실행한다. 리소스 핸들러의 `Read`는 마지막 청크에서도 `true`를 반환하고
  다음 호출에서 `false`(bytes_read=0)로 끝내야 페이지가 실패하지 않는다.
- `CefWindow::AddOverlayView`로 띄운 `popup.html` 오버레이 `CefBrowserView`는 마우스 클릭은 받지만
  키보드 포커스(`document.hasFocus()`)가 잡히지 않는다(포커스 뷰 지정·`SetFocus(true)` 모두 무효).
  그래서 입력이 필요한 UI는 오버레이에 두지 않는다: 페이지 내 찾기(Ctrl+F)는 활성 탭 문서에 shadow DOM
  위젯을 주입하고(`openFindInPage`), 오버레이 메뉴/패널은 클릭·버튼 위주로 둔다. 타이핑이 필요한 이름 입력은
  마우스로 입력칸을 클릭하면 동작한다(그룹 설정/작업 공간).
- 탭을 닫거나 레이아웃을 바꿀 때 `CefBrowserView`를 부모에서 먼저 분리해야 CEF 창이 통째로 닫히지 않는다.
  `views_window`의 `tabWillClose`/`closeOverlay`가 이 순서를 지킨다.
- `CdpServer`의 세션/탭 매핑은 스레드 안전을 가정하지 않는다. 모든 CEF·소켓 콜백은 Qt 메인 스레드(= CEF UI 스레드)에서 처리한다.
- 병렬브라우저 브리지 테스트는 Edge 확장과 릴레이 소켓이 충돌하므로 전용 포트를 쓴다:
  `PC_RELAY_PORT=9433 PC_CTRL_PORT=9436` + `PB_RELAY_URL=ws://127.0.0.1:9433/ext`.
- macOS는 Cocoa `NSApplication`/`CefAppProtocol` 이벤트 루프 통합이 아직 검증되지 않았다.
  Windows 빌드도 이 리눅스 환경에서는 컴파일 검증 전이다.

## 검증

```bash
# 리눅스 스모크 (Xvfb :98 등 디스플레이 필요)
DISPLAY=:98 ./build/host/poc/Release/thuthi_browser_views --open=file:///tmp/page.html
curl -s --unix-socket /tmp/thuthi-browser-control-$(id -u) http://localhost/tabs

# Playwright 연결 (브라우저 실행 중)
node scripts/poc-cdp.mjs

# 찾기(Ctrl+F): 페이지에 주입되는 하이라이트 바 / 인쇄(Ctrl+P): 패널에서 PDF로 ~/Downloads 저장

# 탭 그룹 / 탭 스트립 위치 CLI
node scripts/thuthi-browser.mjs open https://example.org
node scripts/thuthi-browser.mjs group create --title 작업 --color blue --tabs 1,2
node scripts/thuthi-browser.mjs group collapse 1
node scripts/thuthi-browser.mjs layout left      # 상단/왼쪽 전환 (또는 --tabs=left, CB_TABS_POSITION=left)

# parallel-browser 브리지 (전용 데몬 포트)
PC_RELAY_PORT=9433 PC_CTRL_PORT=9436 parallel-browser daemon start &
PB_RELAY_URL=ws://127.0.0.1:9433/ext node scripts/pb-bridge.mjs &
PC_RELAY_PORT=9433 PC_CTRL_PORT=9436 parallel-browser nodejs <<'EOF'
const s = await session('check');
await s.goto('file:///tmp/cb-bench/www/index.html');
out({ title: await s.title() });
await s.close();
EOF
```
