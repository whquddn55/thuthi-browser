# thuthi-browser

경량 크로스플랫폼 커스텀 브라우저. Chromium(CEF 158) 엔진 위에 CEF Views 네이티브 UI와
자체 에이전트/CDP 계층을 얹는다. 확장 없이 parallel-browser 데몬/CLI와 연동한다.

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
  - `main.cpp`: `QCoreApplication`, `external_message_pump`, 16ms `QTimer`로 `CefDoMessageLoopWork()`,
    `ControlServer`/`CdpServer` 시작. Windows는 `wWinMain`.
  - `views_window.*`: `CefWindowDelegate` + `CefButtonDelegate` + `CefTextfieldDelegate`.
    탭 스트립/툴바/콘텐츠 패널. `CefBrowserView`를 콘텐츠 패널에 붙이고 비활성 탭은 `SetVisible(false)`.
  - `browser_tab.*`: 탭 1개. `CefBrowserView` 생성, DevTools 옵저버 등록, 탭 메타(URL/제목/loading).
    **QObject가 수명을 소유**하므로 `AddRef`/`Release` 수동 구현(`delete this` 금지).
  - `browser_tabs.*`: 탭 목록/활성 인덱스/시그널(`tabCreated`, `tabClosed`, `tabMetaChanged`, `tabBrowserReady`).
  - `control_server.*`: 유닉스 소켓 HTTP API. `GET /tabs`, `POST /tabs`, `/tabs/activate`, `/tabs/close`, `/navigate`.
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
