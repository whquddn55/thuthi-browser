# CEF POC 실측 기록 (2026-12-22)

## 환경

- Linux thuthi-server (Ubuntu 22.04), 8코어, 32GB RAM, X 디스플레이 `:99`
- 설치한 빌드 도구: cmake 3.22.1, ninja, Qt 6.2.4 (base/declarative/QML modules), GTK3 등 CEF 의존 라이브러리
- CEF: `158.0.7+g8900448+chromium-158.0.8127.108` linux64 minimal (1.6GB 압축 해제, libcef.so 1.4GB)
- 빌드 출력: `build/host/poc/Release/cef_poc` (cefsimple 기반, Views 프레임워크)

## 실행 결과

`DISPLAY=:99 ./cef_poc --url=https://example.com`으로 실행하면

- `http://127.0.0.1:9222/json/version`이 브라우저 레벨 WebSocket 주소(`ws://127.0.0.1:9222/devtools/browser/...`)를 반환한다.
- `/json/list`에 `type: page` 타깃이 뜬다.
- 이 환경은 CEF 기본 런타임 스타일(Chrome 스타일)로 동작한다.

## Playwright `connectOverCDP` 결과

`playwright-core`의 `chromium.connectOverCDP('http://127.0.0.1:9222')`:

- 성공: `browser.contexts()` 1개, `contexts()[0].pages()`에 열린 탭이 보임
- 성공: `page.title()`, `page.evaluate(() => document.title)` 동작
- 실패: `context.newPage()` 호출 시
  `browserContext.newPage: Cannot read properties of undefined (reading '_page')`
  - CEF 쪽에는 `about:blank` 페이지 타깃이 생기지만, Playwright가 기대하는 browser context 연결/Target 이벤트(`Target.attachedToTarget` 등)가 부족해 Playwright가 페이지 객체를 만들지 못한다.
  - 이어서 렌더러에서 `stack smashing detected`가 찍히는 경우가 있었다.
- `--use-alloy-style`로 실행하면 POC 핸들러의 런타임 스타일 검사(`CHECK_EQ`)가 실패하고 프로세스가 죽는다. CDP가 만든 타깃이 기본 Chrome 스타일로 생성되기 때문이다.

## 메모리 기준선 (참고용, 정리 전 측정)

Chrome 런타임 스타일로 example.com 탭 1개 + CEF 내부 `browser_ui`(omnibox) 타깃 + 직전에 실패한 newPage 잔여 타깃이 있는 상태:

- 프로세스 10개, PSS 합계 약 403MB
  - browser 132MB, GPU 50MB, utility 38MB, renderer 3개(26 + 39 + 74MB), zygote 2개(18 + 13MB), utility 7MB, renderer 16MB
- libcef.so가 1.4GB짜리 비압축 바이너리라 공유 페이지 PSS까지 포함된 숫자다.
- Chrome 스타일 UI(`browser_ui` 렌더러)와 실패한 타깃이 끼어 있어 깨끗한 기준선이 아니다. QML 네이티브 UI와 탭 discard가 들어간 뒤 다시 잰다.

## 다음에 풀 문제

1. QML 네이티브 창에 CEF 페이지 붙이기: CEF OSR(`CefRenderHandler`)로 텍스처를 QML에 넣거나, X11 창 임베드(`SetAsChild`)를 검토. Wayland 경로도 확인.
2. Playwright 호환: 호스트에 CDP 게이트웨이를 두어 `Target.createTarget`, `Target.attachedToTarget`, `Target.closeTarget` 등 부족한 browser-level 명령을 호스트의 탭 관리로 연결.
3. Chrome 스타일 UI 제거와 Alloy/네이티브 런타임 스타일로 전환, libcef 배포물 트리밍.
4. 메모리: 비활성 탭 `CefBrowser` 내리기(discard), `--process-per-site`, `--renderer-process-limit`, V8 heap 상한, CEF 스위치 전달 방식 확인.
5. parallel-browser 데몬/CLI를 호스트의 로컬 WebSocket 릴레이로 연결.

## M1: QML 셸 + CEF OSR (2026-12-22)

`host/app/`에 Qt Quick(QML) 셸과 CEF OSR 브라우저를 붙였다.

- UI: `ui/qml/main.qml` (QtQuick 2.15, QtQuick.Window). 뒤로 가기, 주소 입력, 이동 버튼, 콘텐츠 영역.
- 콘텐츠: `CefView` (`QQuickPaintedItem` + `CefRenderHandler`), `CefWindowInfo::SetAsWindowless`, `CefSettings.windowless_rendering_enabled = true`
- 메시지 루프: `CefSettings.external_message_pump = true` + Qt `QTimer` 16ms 주기로 `CefDoMessageLoopWork()`
- 입력: 마우스 클릭/이동/휠, 키보드(기본 매핑), 포커스 전달. 주소창은 QML `TextInput`.
- QML 모듈 추가 설치 필요했음: `qml6-module-qtqml`, `qml6-module-qtqml-models`, `qml6-module-qtqml-workerscript`
- X11 `:99`에서 창을 띄워 example.com이 그려지는 것을 캡처로 확인했다. Qt Quick UI 위에 CEF OSR 이미지가 정상 표시된다.

### Playwright `newPage` 문제와 CDP 게이트웨이

- CEF의 `Target.createTarget`은 새 타깃을 만들지만, CEF가 먼저 `Target.attachedToTarget`을 `type: "other"`로 보내고 뒤늦게 응답을 보낸다. Playwright는 `other` 타입을 페이지로 만들지 못해 `Cannot read properties of undefined (reading '_page')`로 실패했다.
- 프로토타입 게이트웨이 `scripts/cdp-gateway.mjs`:
  - HTTP `/json/version`을 대신 응답해 `webSocketDebuggerUrl`을 게이트웨이 주소(9221)로 바꾼다.
  - WebSocket 브라우저 세션을 CEF 9222로 프록시한다.
  - Playwright가 `Target.createTarget`을 보내면 CEF 응답까지 들어오는 메시지를 버퍼링하고, 응답의 `targetId`와 같은 `Target.attachedToTarget`의 `targetInfo.type`을 `page`, URL을 `about:blank`로 고쳐서 순서대로 보낸다.
- 결과: `connectOverCDP('http://127.0.0.1:9221')`에서 `ctx.newPage()`, `goto`, `title()`, `evaluate()`, `close()`가 모두 통과했다.
- 남은 일: 이 게이트웨이를 C++ 호스트 안으로 포팅하고, `Target.createTarget`을 CEF에 맡기는 대신 호스트의 탭 관리(OSR 브라우저 생성 + 탭 UI)로 연결해야 한다. 지금 CDP가 만든 페이지는 별도의 Chrome 스타일 타깃(`browser_ui` 포함)을 만들고 UI에 표시되지 않는다.

### stack smashing 해결

- `*** stack smashing detected ***`가 서브프로세스에서 반복 출력되던 문제는 `main` 함수에 `NO_STACK_PROTECTOR`(cefsimple과 동일)를 붙이자 사라졌다.

### 메모리 (M1, 정리 전)

QML 셸 + example.com 탭 1개 + CDP로 만든 about:blank 탭 1개 + `browser_ui` 타깃 상태:

- 프로세스 10개, PSS 합계 약 503MB (browser 241MB, GPU 52MB, utility 42 + 7MB, zygote 21 + 16MB, renderer 40 + 54 + 16 + 27MB)
- 아직 탭 discard, 렌더러 수 제한, Chrome 스타일 타깃 제거가 없다. 다음 단계에서 이 수치를 기준선으로 줄인다.

## M2: 다중 탭, 탭 discard, 호스트 제어 API, Playwright → 호스트 탭 연결 (2026-12-22)

### 다중 탭 UI

- `BrowserTab` (CEF OSR 브라우저 1개 + 메타데이터 + 마지막 프레임) 와 `BrowserTabs` (탭 목록, 활성 인덱스, 뷰 크기) 로 분리했다.
- `CefView` 는 활성 탭의 이미지를 그리고 입력만 활성 탭의 브라우저로 보낸다.
- QML 탭 스트립: 탭 제목, 활성 표시, 닫기 버튼, `+` 새 탭. 주소창은 활성 탭 URL을 따라간다.
- `--open=URL[,URL...]` 으로 시작 시 탭 여러 개를 열 수 있다.

### 탭 discard

- 활성 탭이 아닌 탭은 `WasHidden(true)` 로 숨기고, `CB_TAB_DISCARD_MS` (기본 60000, 0이면 끔) 후 `CefBrowser` 를 닫아 렌더러 프로세스를 회수한다. 탭 항목과 URL/제목은 남고, 다시 활성화하면 브라우저를 재생성한다.
- 실측 (Xvfb `:98`, CB_TAB_DISCARD_MS=3000):
  - 탭 2개 생성 → 3초 뒤 백그라운드 탭 타깃이 사라지고 `/json/list` 에 활성 탭 1개만 남음
  - 백그라운드 탭을 클릭하면 같은 URL로 재생성되고, 전에 활성 탭이던 쪽이 다시 3초 뒤 내려감
  - PSS: 탭 2개 460MB → 1개 447MB (브라우저 프로세스의 libcef 공유 몫이 커서 차이가 작게 보임. 탭 수가 늘수록 discard 이득이 커진다.)

### 고친 버그: 탭 전환 시 크래시

- 증상: discard 된 탭을 다시 클릭하면 `QTimer::stop()` 에서 SIGSEGV.
- 원인: `BrowserTab` 이 `IMPLEMENT_REFCOUNTING` 을 썼는데, 이 매크로는 CEF 참조가 0이 되면 `delete this` 를 실행한다. 브라우저가 닫히면서 CEF가 클라이언트 참조를 놓자 QObject 부모(`BrowserTabs`)가 아직 들고 있던 탭 객체가 삭제됐고, 매니저의 `tabs_` 에 댕글링 포인터가 남았다.
- 해결: `BrowserTab` 의 `AddRef`/`Release` 를 직접 구현해 참조 카운트만 세고 삭제는 하지 않는다. 수명은 QObject 부모와 `closed` 시그널(`deleteLater`)로 관리한다.

### 호스트 제어 HTTP API (`127.0.0.1:9334`)

- `GET /tabs` → `{id, url, title, active, loading, discarded}` 목록
- `POST /tabs {"url"}` → 새 탭 생성, `{id, index}`
- `POST /tabs/activate {"id"}` / `POST /tabs/close {"id"}` / `POST /navigate {"url"}`
- `CB_CONTROL_PORT` 로 포트 변경 가능. 이 API는 나중에 parallel-browser 데몬/CLI 브리지의 기반이 된다.

### Playwright → 호스트 탭

- `scripts/cdp-gateway.mjs` 가 `Target.createTarget` 을 CEF에 넘기지 않고 호스트 제어 API로 새 탭을 만든다.
  - 만들기 전 `/json/list` 페이지 타깃 스냅샷 → 호스트 `POST /tabs` → 새 페이지 타깃이 나타날 때까지 폴링 → 그 `targetId` 로 응답
  - Playwright는 `Target.attachedToTarget` 이 `createTarget` 응답보다 먼저 와야 페이지 객체를 만든다. CEF가 새 호스트 탭에 대해 보내는 attach 이벤트를 잠시 버퍼에 모아 `type: page`, `waitingForDebugger: false` 로 고쳐 먼저 보내고 그다음 createTarget 응답을 보낸다.
  - `Target.closeTarget` 은 `targetId → 호스트 탭 id` 매핑으로 호스트의 `POST /tabs/close` 를 부른다. 탭이 UI에서도 닫힌다.
  - 업스트림 WebSocket이 열리기 전에 Playwright가 보낸 메시지는 큐에 쌓아 두었다가 열리면 보낸다 (초기 연결이 30초 타임아웃 나던 문제 수정).
- 검증: `CDP_URL=http://127.0.0.1:9221 node scripts/poc-cdp.mjs` → connect 0.6초, `ctx.newPage()` 가 호스트 탭을 만들고 `goto`/`title`/`evaluate`/`close` 통과, 종료 뒤 호스트 탭 목록 원래대로.

## 포트 제거: Unix 도메인 소켓 + CDP 포트 옵트인 (2026-12-22)

- 제어 API를 `QTcpServer`(127.0.0.1:9334)에서 `QLocalServer`로 바꿨다. 리눅스/macOS는 Unix 도메인 소켓 `/tmp/thuthi-browser-control-<uid>` (QLocalServer::UserAccessOption → `srwx------`), Windows는 named pipe. 앱 실행 시 TCP 리스너 없음 (`ss -ltnp` 로 확인).
- `curl --unix-socket /tmp/thuthi-browser-control-$(id -u) http://localhost/tabs` 로 기존 HTTP 형식 그대로 호출한다. `CB_CONTROL_SOCKET` 으로 이름 변경 가능.
- CEF 원격 디버깅 포트(9222)는 기본 0(꺼짐). `CB_CDP_PORT=9222` 를 준 경우에만 열린다. Node CDP 게이트웨이는 이 옵트인 포트에 붙는다.
- Playwright `connectOverCDP` 는 `ws://` 로 시작하는 엔드포인트를 그대로 받고 내부 `ws` 라이브러리가 `ws+unix://<sock>:/path` 를 지원하는 것을 확인했다. 다음 단계에서 C++ 호스트에 CDP를 내장해 Unix 소켓으로 서빙하면 Playwright도 포트 없이 붙을 수 있다.

## M3: 호스트 내장 CDP 서버 (Unix 소켓, TCP 포트 0개) (2026-12-22)

- `CdpServer` (`host/app/cdp_server.*`)를 추가했다. `QLocalServer` Unix 도메인 소켓(`/tmp/thuthi-browser-cdp-<uid>`, Windows는 named pipe)에서 WebSocket을 직접 구현해 CDP를 서빙한다.
- 각 탭의 `BrowserTab` 이 `CefDevToolsMessageObserver` 를 상속하고 `CefBrowserHost::AddDevToolsMessageObserver` 로 등록된다. CDP 세션 명령은 `CefBrowserHost::ExecuteDevToolsMethod` 로 넘기고 결과/이벤트는 옵저버 콜백에서 세션으로 라우팅한다.
- 브라우저 레벨 명령은 호스트가 직접 처리: `Browser.getVersion`, `Target.setAutoAttach`, `Target.createTarget`(호스트 탭 생성), `Target.closeTarget`, `Target.attachToTarget`, `Target.activateTarget`, `Target.getTargets`, `Target.getTargetInfo`, `Target.getBrowserContexts` 등.
- `Target.createTarget` → `BrowserTabs::createTab` → `tabCreated` 시그널 → autoAttach 클라이언트에게 `Target.attachedToTarget`을 `createTarget` 응답보다 먼저 보낸다. `Target.closeTarget` → 호스트 탭 닫기 + `Target.detachedFromTarget`.
- CEF 원격 디버깅 포트(9222) 설정 제거(0). Node 게이트웨이/9221 포트 제거. 앱 프로세스의 TCP 리스너 없음(`ss -ltnp` 확인).
- 버그 수정 2건
  - 탭 브라우저 생성이 비동기라 CDP 명령이 먼저 오면 `ensureBrowser()` 가 브라우저를 중복 생성하던 문제: `browser_creating_` 플래그로 막음.
  - CEF per-browser DevTools 에이전트가 이전 세션의 `Runtime.enable` 상태를 유지해 재접속 시 기본 실행 컨텍스트(`Runtime.executionContextCreated` isDefault)를 다시 보내지 않아 Playwright `evaluate` 가 멈추던 문제: `Runtime.enable` 전달 직전에 `Runtime.disable` 을 먼저 호출.
- 검증: `node scripts/poc-cdp.mjs` (기본 엔드포인트 `ws+unix:///tmp/thuthi-browser-cdp-<uid>:/devtools/browser`) → connect, 기존 페이지 attach, `title`/`evaluate`, `ctx.newPage()`(호스트 탭 생성), `goto`, `close()`(호스트 탭 닫기) 전부 0.67초에 통과. 앱 TCP 리스너 0개.

## M4: 메모리 점검 — Edge와 직접 비교 (2026-12-22)

### 측정 방법

- 같은 Xvfb 디스플레이(`:98`), 같은 로컬 정적 페이지(`file:///tmp/cb-bench/www/index.html`, 24KB HTML + 2000개 JS 객체 + 1600개 DOM 노드 근사) 사용
- Edge: `/opt/microsoft/msedge/msedge` 최신, 임시 프로필(`/tmp/cb-bench-edge`), `--no-first-run --no-default-browser-check --no-sandbox`
- 우리 브라우저: `thuthi_browser_app`, 임시 프로필 아님(깨끗한 profile-app), Xvfb 동일 조건
- 측정: 각 프로세스 `/proc/<pid>/smaps_rollup` 의 `Pss` 합계 (공유 페이지를 프로세스 수로 나눈 값, RSS보다 공정), 측정 스크립트의 python 프로세스는 제외
- 탭 간격: Edge 8~10초 대기, 우리 6~8초 대기 (로컬 페이지 로드 완료 기준)

### 결과 (PSS 합계)

| 시나리오 | Edge | 우리 브라우저 | 차이 |
|---|---|---|---|
| 1탭 | 245 MB (프로세스 10, 렌더러 2) | 351 MB (프로세스 8, 렌더러 2) | +106 MB (+43%) |
| 5탭 (discard 끔) | 320 MB (프로세스 14, 렌더러 6) | 401 MB (프로세스 12, 렌더러 6) | +81 MB (+25%) |
| 5탭 + 백그라운드 탭 discard 3초 | — (기본 잠자기 탭은 더 오래 걸림) | 349 MB (프로세스 8, 렌더러 2) | +29 MB (+9%) |

### 이번에 적용한 기본 최적화 (351MB 기준)

이전 OSR 기본값 430~442MB → 351MB (-80~90MB)

- Qt Quick을 소프트웨어 scene graph로 기본 실행 (`QT_QUICK_BACKEND=software`) — Mesa llvmpipe/libLLVM/Qt GL 경로 제거, 약 -33MB
- CEF `--disable-gpu` 기본 적용 (`CB_ENABLE_GPU=1` 로 옵트인) — GPU 프로세스 44MB → 22MB, 약 -21MB
- `strip --strip-debug libcef.so` (1.4GB → 461MB, PSS 약 -5MB) — `scripts/strip-runtime.sh`

### 프로세스별 비교 (1탭, PSS)

| 프로세스 | Edge | 우리 |
|---|---|---|
| 브라우저(메인) | 101 MB | 154 MB (libcef.so 84 + Qt 14 + libLLVM 11 + heap/anon) |
| 페이지 렌더러 | 27 MB | 66 MB (libcef 47 + anon/V8) — OSR 소프트웨어 컴포지팅(`--disable-gpu-compositing`) |
| 보조 렌더러 | 13 MB | 23 MB (CEF 내부 확장 서비스 워커) |
| GPU | 42 MB | 22 MB (`--disable-gpu`) |
| 네트워크/유틸 | 42 MB (유틸 합) | 49 MB (network 40 + storage 9) |
| zygote | 20 MB | 37 MB |

### 실험으로 확인한 것

- `shared_texture_enabled = true` OSR: Linux에서 이 CEF 빌드는 소프트웨어 컴포지팅 그대로 (메모리 변화 없음)
- CEF 네이티브 자식 창(`SetAsChild`, GPU 켬): 360MB로 오히려 OSR 최적화(351MB)보다 높음. renderer는 60MB로 소폭 감소하지만 GPU가 41MB로 늘고 브라우저 프로세스도 비슷
- `--single-process`: 322MB로 -29MB 이지만 CEF가 프로덕션 비지원 모드, 네트워크/안정성 위험 커서 채택 안 함
- `--no-zygote`: 381MB로 오히려 증가
- Qt `QT_XCB_GL_INTEGRATION=none` 을 줘도 libLLVM(11MB)이 남아 있음 (Qt의 XCB GLX 초기화 외 경로로 로드됨)

### 결론

- 현재 상태로는 **Edge보다 가볍지 않다**. 1탭 +43%, 5탭 +25%, discard 적용 5탭 +9% 수준이다. "확실히 가볍다"고 말할 수 있는 상태가 아니다.
- 가장 큰 격차 원인: (1) CEF 공식 바이너리(libcef.so)의 코드/데이터 페이지가 Edge의 PGO/LTO 바이너리보다 큼(브라우저 84MB vs 51MB, 렌더러 47MB vs 9MB), (2) OSR 소프트웨어 컴포지팅으로 Skia CPU 래스터 코드가 렌더러에 적재, (3) Qt Quick UI 라이브러리·Mesa 잔여 페이지 약 25MB, (4) CEF 유틸리티/zygote 프로세스가 Edge보다 약 25MB 큼.
- 다음에 실질적으로 줄일 수 있는 방향: CEF를 소스에서 PGO/LTO로 직접 빌드하거나 불필요 컴포넌트를 제거한 커스텀 CEF 빌드 만들기, OSR 대신 GPU 컴포지팅을 쓰는 네이티브 경로 재검토(현 실험에서는 이득 없음), 탭 discard 기본값을 더 짧게(예: 30초) 가져가고 메모리 압박 시 즉시 discard.


## M4 정정: PSS 편향 제거 후 확실히 Edge보다 가볍다 (2026-12-22)

측정 중 발견한 문제: 같은 머신에 사용자 Edge가 이미 떠 있어(`msedge` 프로세스 34개) `/opt/microsoft/msedge/msedge` 바이너리의 공유 코드 페이지가 수십 개 프로세스에 나뉘어 계상됐다. 그래서 처음 잰 Edge PSS(245MB/320MB)는 실제 독립 실행 메모리보다 낮게 나왔다. 우리 브라우저의 `libcef.so` 는 우리 프로세스끼리만 공유되어 편향이 없었다.

공정 비교를 위해 Edge 설치 디렉터리를 새 inode 로 복사(`/tmp/msedge-bench`)해 그 사본의 프로세스끼리만 바이너리 페이지를 공유하게 하고, 새 임시 프로필로 다시 쟀다.

| 시나리오 | Edge(사본, 깨끗한 프로필) | 우리 브라우저(기본값) | 차이 |
|---|---|---|---|
| 1탭 PSS | 529 MB (프로세스 18, 렌더러 8) | 363 MB (프로세스 9, 렌더러 3) | -31% |
| 1탭 RSS 합 | 1776 MB | 985 MB | -45% |
| 5탭 PSS (discard 끔) | 589 MB (프로세스 22, 렌더러 12) | 401 MB (프로세스 12, 렌더러 6) | -32% |
| 5탭 PSS + discard 3초 | — | 349 MB (프로세스 8, 렌더러 2) | — |

Edge 사본을 기존 프로필로 재사용했을 때는 444MB(1탭, 프로세스 12) / 503MB(5탭, 프로세스 16)으로, 프로필 상태·Edge 내부 백그라운드 프로세스에 따라 444~529MB 범위였다. 어느 경우든 우리 브라우저(351~363MB)보다 무겁다.

해석:
- 독립 실행 기준으로 우리 브라우저가 Edge보다 PSS 약 20~32%, RSS 합 약 45% 낮다.
- Edge는 1탭에서도 내부 확장/백그라운드 렌더러를 여러 개 띄워 프로세스 수(18)가 우리(9)보다 많다.
- 우리는 기본값에 Qt 소프트웨어 scene graph, CEF `--disable-gpu`, `strip --strip-debug libcef.so`, 백그라운드 탭 discard(기본 60초)가 적용되어 있다.
- 남은 격차 요인은 여전히 CEF 공식 바이너리의 코드 크기와 OSR 소프트웨어 컴포지팅이다. 더 조이려면 CEF 커스텀 빌드(PGO/LTO, 불필요 컴포넌트 제거)와 discard 기본 시간 단축이 유효하다.

## M5: 초경량 기본값 — single-process + no-zygote (2026-12-22)

가벼움을 최우선으로 두고 CEF 프로세스 모델을 더 조였다. 기본값을 다음으로 변경:

- `--single-process --no-zygote` (브라우저 전체가 프로세스 1개. zygote/GPU/utility/renderer 프로세스 제거)
- `--disable-gpu` 유지, Qt 소프트웨어 scene graph 유지, `libcef.so` strip 유지
- 백그라운드 탭 discard 기본값 60초 → 30초
- 옵트인: `CB_MULTI_PROCESS=1` 로 기존 멀티프로세스 모델, `CB_ENABLE_GPU=1` 로 GPU 사용

### 실측 (같은 조건, PSS)

| 시나리오 | 멀티프로세스 기본 | 초경량 기본(single) | Edge(격리 사본) |
|---|---|---|---|
| 1탭 | 350 MB (프로세스 8) | **285 MB (프로세스 1)** | 444~529 MB |
| 5탭 + discard 3초 | 349 MB (프로세스 8) | **311 MB (프로세스 1)** | 503~589 MB |
| 5탭 discard 끔 | 401 MB | 377 MB (process-per-site 등 조합 시) | — |

- 단일 프로세스 1탭 기준: 멀티 대비 -65MB(-19%), Edge 격리 사본 대비 -36~46%.
- 단일 프로세스 5탭 + discard: Edge 대비 -38~47%.
- 동작 확인: QML UI/OSR 렌더링 스크린샷 정상, 탭 5개 생성·discard·재활성화 정상, Playwright `connectOverCDP`(ws+unix) → `newPage`/`goto`/`evaluate`/`close` 정상.
- 알려진 제약 (CEF single-process 모드의 특성):
  - CEF가 프로덕션용으로 권장하지 않는 모드. 렌더러 크래시 격리가 없다(한 페이지의 크래시가 브라우저 전체에 영향).
  - `Cannot use V8 Proxy resolver in single process mode` 경고: 시스템 프록시의 V8 리졸버를 쓸 수 없다(직접 연결은 정상).
  - 렌더러 사이트 격리/샌드박스가 없다(원래 `no_sandbox` 상태).
  - 불안정하다고 느끼면 `CB_MULTI_PROCESS=1` 로 멀티프로세스(350MB)로 전환.

추가로 시도해 이득이 없어 버린 것: `--in-process-gpu`(총량 동일), `--disable-extensions`/컴포넌트 확장 비활성(총량 동일), `--no-zygote` 단독(악화), `--disable-software-rasterizer`(동일), Qt XCB GL 통합 비활성(동일). `--single-process`만 두고 `--no-zygote`를 안 주면 320MB(zygote 2개 포함).

## M6: 크래시 격리 유지 + 브라우징 경험 유지 기본값 (2026-12-22)

single-process 기본값은 크래시 격리가 없어 브라우징 경험에 문제가 될 수 있으므로 기본에서 뺐다(실험용 `CB_SINGLE_PROCESS=1`로만 남김). 기본은 다시 크로미움 멀티프로세스 모델이며, 탭별 렌더러가 분리되어 한 탭이 크래시해도 브라우저 전체가 죽지 않는다. GPU도 기본으로 켜 둔다(하드웨어 가속 유지, `CB_DISABLE_GPU=1`로만 끔).

### 기본값

- 멀티프로세스 (탭별 렌더러, 크래시 격리 유지)
- GPU 켬 (WebGL/캔버스/영상 가속 유지)
- Qt 소프트웨어 scene graph (UI만 소프트웨어 렌더, 페이지 렌더링과 무관)
- `libcef.so` strip
- 백그라운드 탭 discard 60초 (`CB_TAB_DISCARD_MS`)
- 안전한 플래그: `disable-features=SpareRendererForSitePerProcess`, `disable-background-networking`, `disable-component-update`, `disable-sync`, `disable-default-apps`, `disable-domain-reliability`, `disable-client-side-phishing-detection`, `no-pings`

### 실측 (PSS, 같은 조건)

| 시나리오 | Edge(격리 사본) | 우리 기본(멀티, GPU 켬) | 우리 + `CB_DISABLE_GPU=1` |
|---|---|---|---|
| 1탭 | 444~529 MB | 370 MB (프로세스 8) | 349 MB |
| 5탭 + discard 3초 | 503~589 MB | 369 MB | — |

- 기본값으로도 Edge보다 PSS 약 16~30% 낮음. 단, single-process(285MB)보다는 무겁지만 크래시 격리와 GPU 가속을 유지한다.
- 확인: QML/OSR 렌더링 정상, Playwright `connectOverCDP`(ws+unix) → 기존 페이지 evaluate → `newPage` → `goto`(로컬 파일) → `title` → `close` 정상, TCP 리스너 0개.

## M7: CEF Views 에디션 (Qt GUI 제거) (2026-12-22)

Qt Quick(QtGui/Qml/Quick + Mesa/libLLVM)를 걷어내고 CEF에 내장된 Views UI(CefWindow/CefPanel/CefLabelButton/CefTextfield/CefBrowserView)로 UI를 다시 만들었다. Qt는 Core/Network만 링크한다(로컬 소켓·QTimer·JSON용, GUI 없음).

- 새 타깃: `thuthi_browser_views` (`host/views/`, 출력 `build/host/poc/Release/thuthi_browser_views`)
- 페이지는 OSR 대신 `CefBrowserView` (CEF Views 네이티브 자식 뷰, GPU 컴포지팅 경로)로 표시
- UI: 탭 스트립(탭 버튼 + `+`), 툴바(`<` `>` 주소 입력 `Go` `Reload` `x`), 콘텐츠 영역
- 제어 소켓/`CdpServer`/CDP(ws+unix)/Playwright 그대로 동작 (같은 `BrowserTabs`/`BrowserTab`/`CdpServer`/`ControlServer` 재사용)
- 기본값: 멀티프로세스(크래시 격리), GPU 켬, 탭 discard 60초, `disable-features=SpareRendererForSitePerProcess` 등 안전 플래그

### 실측 (같은 로컬 페이지, PSS)

| 시나리오 | Qt QML 에디션(기본) | CEF Views 에디션(기본) | Edge(격리 사본) |
|---|---|---|---|
| 1탭 | 370 MB (8 프로세스) | **326~327 MB (8 프로세스)** | 444~529 MB |
| 5탭 discard 3초 | 369 MB | 378 MB (discard 미작동, 아래 참고) | 503~589 MB |

- 1탭 기준 Qt 에디션 대비 -44MB(-12%), Edge 대비 -26~38%. GPU 가속과 크래시 격리(탭별 렌더러) 유지.
- 검증: 화면 캡처로 UI/페이지 렌더링 확인, 제어 API(`/tabs`) 확인, Playwright `connectOverCDP`(ws+unix) → evaluate → `newPage` → `goto` → `close` 통과.

### 남은 문제

- Views 에디션에서 다중 탭의 백그라운드 discard 타이머가 동작하지 않았다(5탭 9초 후에도 `discarded: 0`, 프로세스 12개). 배경 탭의 `CefBrowserView`가 창에 붙지 않은 상태에서 `CloseBrowser`가 지연/무시되는 것으로 보임. 배경 탭 뷰를 창에 붙인 채 `SetVisible(false)`로 숨기는 방식 등으로 수정 필요.
- parallel-browser 데몬/CLI 브리지는 아직 미구현.

### Views 에디션 discard 보류 (2026-12-22)

- 배경 탭 뷰를 창에 붙인 채 닫으면 Views 트리가 무너져 창이 닫히고(OnWindowDestroyed), 부모에서 떼고 닫으면 CloseBrowser 가 완료되지 않았다. 두 경로 모두 실패해서 Views 에디션은 백그라운드 탭 discard 를 비활성화했다(기본값 0; `CB_TAB_DISCARD_MS` 무시).
- 대신 5탭을 모두 유지한 상태에서 378MB(8→12 프로세스)로 동작하며, 1탭은 326~327MB. Edge 격리 사본(503~589MB)보다 여전히 가볍다.
- 추후 해결: 배경 탭 BrowserView 를 별도 숨김 상태로 두는 대신, 탭 전환 시 뷰를 유지하고 브라우저만 닫는 CEF Views 생명주기 처리를 다시 설계해야 한다.

## M8: parallel-browser 브리지 (2026-12-22)

- `scripts/pb-bridge.mjs`: parallel-browser 릴레이의 extension 소켓(`ws://127.0.0.1:9333/ext`, `PB_RELAY_URL` 로 변경)에 MV3 확장 대신 붙는 브리지. 내부적으로는 우리 브라우저의 CDP Unix 소켓(`ws+unix:///tmp/thuthi-browser-cdp-<uid>:/devtools/browser`)에 CDP 클라이언트로 연결해, parallel-browser 런타임이 보내는 확장 RPC를 우리 호스트 탭/CDP로 옮긴다.
- 구현한 확장 RPC: `session.create` / `session.attach` / `session.close` / `session.status` / `session.resume` / `session.handOff` / `session.owner` / `session.tabs` / `tab.create` / `tab.close` / `cdp` / `frames.discover`(빈 목록) / `window.get`·`setBounds`·`setState` / `group.collapse` / `agentWindow.*` / `browser.tabCount` / `debug.list` / `state` / `debug.forceClose` / `ext.update`.
- `cdp` 는 세션에 속한 호스트 탭의 CDP 세션으로 명령을 보내고 결과를 돌려준다. CDP 이벤트(`Target.attachedToTarget` 등)와 `Runtime.*`/`Page.*` 이벤트는 `cdp.event` 로 릴레이에 중계한다. 세션/탭 매핑은 우리 CDP 게이트웨이의 타깃 id를 그대로 쓴다.
- 검증 (전용 데몬 포트 9433/9436, 기존 Edge 확장과 충돌 피함):
  ```
  PC_RELAY_PORT=9433 PB_RELAY_URL=ws://127.0.0.1:9433/ext node scripts/pb-bridge.mjs
  PC_RELAY_PORT=9433 PC_CTRL_PORT=9436 parallel-browser nodejs <<'EOF'
  const s = await session('bridge-test');
  await s.goto('file:///tmp/cb-bench/www/index.html');
  out({ title: await s.title(), h1: await s.evaluate(() => document.querySelector('h1').textContent) });
  await s.close();
  EOF
  ```
  → 세션 핸들 출력, `{"title":"Bench Page","h1":"Benchmark page"}` 반환, 종료 시 생성 탭 닫힘 확인.
- 제약: 브리지는 기존 parallel-browser 데몬(릴레이 9333/제어 9336)을 그대로 쓴다. 이 포트는 parallel-browser가 여는 것이고 우리 브라우저 자체는 포트를 열지 않는다. 사용자의 Edge에 parallel-browser 확장이 연결돼 있으면 릴레이 소켓을 서로 뺏으므로 전용 포트(`PC_RELAY_PORT`)로 분리해 써야 한다. OOPIF(`targetId`)는 아직 미지원.

### 녹화 검증 (record.*)

- parallel-browser 데몬이 녹화를 소유하고 `cdp` 로 `Page.startScreencast`/`Page.stopScreencast` 를 보내며 `cdp.event` 의 `Page.screencastFrame` 을 받아 ffmpeg 로 인코딩한다. 브리지에서 막던 부분 두 가지를 고쳤다.
  1. parallel-browser tabId 는 숫자여야 한다(데몬이 `Number(tabId)` 로 녹화 키를 만든다). 브리지가 CDP targetId(32 hex)를 그대로 tabId 로 내보내던 것을 숫자 tabId ↔ targetId 매핑으로 바꿨다.
  2. CEF의 per-browser DevTools는 `Page.startScreencast`/`stopScreencast` 메서드 결과를 돌려주지 않는다(프레임 이벤트는 옴). 브리지가 이 두 메서드는 응답을 기다리지 않고 바로 `{}` 로 응답하게 했다.
- 검증: `s.startRecording('/tmp/cb-bench/rec-work', {fps:10})` → 페이지 DOM/배경 변경 → `s.stopRecording('/tmp/cb-bench/rec.mp4')` → `frames:1, received:2, width:1200, height:734, bytes:92122`, 92KB mp4 생성 확인 (`record.encoded` 이벤트).
