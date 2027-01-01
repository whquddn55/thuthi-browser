# thuthi-browser

경량 크로스플랫폼 커스텀 브라우저. Chromium(CEF 158) 엔진 위에 CEF Views 창 셸과
HTML/CSS 크롬 UI, 자체 에이전트/CDP 계층을 얹는다. parallel-browser를 데몬·명령까지 내장한다.

## 핵심 불변식

- **브라우저는 TCP 포트를 열지 않는다.** 제어와 CDP 모두 `QLocalServer` 유닉스 소켓 /
  Windows named pipe만 쓴다. CEF `remote_debugging_port = 0`.
  - Linux/macOS: `/tmp/thuthi-browser-control-<uid>`, `/tmp/thuthi-browser-cdp-<uid>`
  - Windows: `\\.\pipe\thuthi-browser-control`, `\\.\pipe\thuthi-browser-cdp`
  - 예외는 휴대폰 연결 하나다. 사용자가 정했다. 자기 Tailscale 주소에서만, 연결된 폰이 있을 때만 듣는다(`phone_link.*`).
- **크래시 격리 기본 유지.** 멀티프로세스가 기본이다. `single-process`/`no-zygote`는
  `CB_SINGLE_PROCESS=1` 실험용 옵션으로만 두고 기본값으로 쓰지 않는다.
- **GPU 가속 기본 켬.** `CB_DISABLE_GPU=1`은 GPU 없는 서버/디버깅용 옵션이다.
- **페이지 샌드박스 기본 켬.** `SandboxActive()`가 정한다. `CB_NO_SANDBOX=1`은 디버깅용이다.
- **비밀번호는 브라우저에 내장한 금고에만 둔다.** OS 키링을 쓰지 않는다. 사용자가 누르지 않으면 채우지 않는다. 아래 "비밀번호 금고" 규칙을 지킨다.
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
  - **UI 구조**: 크롬 UI 전체를 `CefBrowserView`에 로드한 HTML/CSS/JS(`thb://chrome/chrome.html`)로 그린다.
    창 껍데기(CEF Views)는 세로 박스 `[chrome 뷰(탭 줄+툴바 86px 또는 툴바 46px, 찾기 막대가 열리면 더 높음)] + [콘텐츠 패널]`
    이고, 왼쪽 세로 탭 모드에서는 그 앞에 사이드바 크롬 뷰(224px)를 붙인다.
  - `main.cpp`: 리눅스는 `CefRunMessageLoop()`가 Qt 이벤트까지 돌리고(`CanUseCefMessageLoop`), 나머지는
    `external_message_pump`를 쓴다. 주기적 타이머로 폴링하지 않는다(유휴 CPU 0에 가까워야 한다).
    같은 프로필로 두 번째 실행하면 첫 브라우저가 넘겨받으므로 종료 코드 24를 0으로 바꾼다.
  - `app.*`: `CefApp`. 안전한 플래그만 추가. `ProfileDir()`(프로필 위치), `UrlsFromArguments`(실행 인자),
    `OnAlreadyRunningAppRelaunch`(두 번째 실행 → 기존 창에 탭. 항상 true를 돌려줘야 CEF 기본 창이 안 뜬다).
  - `thb_scheme.h`: `thb` 스킴 등록. 모든 프로세스(맥 Helper 포함)에서 같은 플래그로 등록한다.
  - `views_window.*`: 창, 탭 뷰 배치, 포커스, 단축키(`kShortcuts` → `CefWindow::SetAccelerator`), 오버레이,
    `/api/state`·`/api/action` 처리, 저장(`thuthi-ui.json`: 즐겨찾기·기록·작업 공간·설정·세션·창 크기).
    창마다 하나씩 있다(`g_windows`). 시간이 걸리는 작업은 `StartOperation()`이 번호를 주고 페이지가 `result`로 묻는다.
    상태가 바뀌면 `notifyUi()`가 페이지의 `thbState(...)`를 부른다. 크롬 페이지는 폴링하지 않는다.
  - 창은 frameless다. 드래그는 `-webkit-app-region`(CEF draggable regions), 크기 조절은 바깥 4px 테두리로 한다.
  - `chrome_ui.*`: `thb://chrome/*` 리소스와 API 핸들러, 크롬 페이지용 `ChromeUiView`.
    페이지 프로세스가 죽으면 다시 불러오고 포커스를 되돌린다.
  - `browser_tab.*`: 탭 1개. 팝업(`window.opener` 유지), 권한·로그인 요청(`TabPrompt`), 다운로드, 개발자 도구 창,
    오류 페이지, 재우기(`discard`). **QObject가 수명을 소유**하므로 `AddRef`/`Release`를 직접 구현한다(`delete this` 금지).
    닫힌 탭은 참조가 모두 풀린 뒤 `BrowserTabs::reapTab`이 지운다.
    `url_`은 가려는 주소, `arrived_url_`은 화면에 있는 페이지의 주소다. 방문 기록은 둘이 같을 때만 남긴다(`arrived()`).
  - `all_tabs.*`: 모든 창의 탭. 시크릿 창은 제어 소켓·CDP에 보이지 않는다(`scriptTabs`).
  - `user_data.*`: 즐겨찾기·기록·작업 공간·설정·세션을 저장한다. 창이 여럿이어도 하나다.
    - 설정은 고르지 않은 것까지 저장된다. 기본값을 바꾸면 이미 쓰는 사람에게도 가도록 `kVersion`(폰은 `UserData.VERSION`)을 올리고 옮긴다.
  - 무엇을 여는 자리든 휠 버튼·Ctrl은 뒤쪽 새 탭, Shift는 새 창이다(`where`, `openElsewhere`). `openUrl`은 에이전트가 다루는 탭에 주지 않는다.
  - `vault.*`: 비밀번호 금고. `site_data.*`: 사이트 권한과 쿠키·저장소 지우기.
  - `suggestions.*`: 주소창 제안.
  - `browser_import.*`: 다른 브라우저의 즐겨찾기·방문 기록·비밀번호·쿠키 가져오기. 원본은 건드리지 않고 프로필 폴더에 복사해 읽은 뒤 지운다. `safe_storage.*`가 그 브라우저의 열쇠로 푼다.
    - 윈도우의 `v20`(앱에 묶은 암호화)은 풀지 않는다. 우회하지 말고 그렇다고 알린다.
    - 시험은 지어낸 프로필로 한다(`EDGE_FILES`). 사용자의 진짜 프로필과 키링을 쓰지 않는다.
  - 로그인 칸의 목록(`fill`): 페이지가 `field`로 칸의 자리를 알리면 창이 그 아래에 띄운다. 주소창 제안처럼 포커스는 페이지에 남고, 고르는 키만 `takeFillKey()`가 가져간다. 고르기 전에는 채우지 않는다.
    Chromium도 같은 자리에 예전에 친 글을 띄우므로, 우리 목록이 있을 때는 `page.js`가 그 칸의 `autocomplete`를 잠시 끈다.
  - `search_suggestions.*`: 치는 동안 검색 엔진에 묻는 것. Enter 전에 글자가 밖으로 나가는 곳은 여기뿐이다. `mayAsk()`가 막는 것(주소로 보이는 글)과
    시크릿 창에서는 보내지 않는다. 답은 늘 목록 뒤에만 붙인다. 위에 끼우면 고르던 줄이 바뀐다. 시험은 `CB_SUGGEST_URL`로 한다.
  - `ask_engine.*`: CEF에 함수가 없는 것을 DevTools로 한 번 묻는다(뒤로 목록, 캡처, 페이지 저장). 어떤 답은 호출이 돌아오기 전에 온다.
  - `link_address.*`: 링크 주소 표시. 페이지가 아니라 창이 그린다. 포커스를 받지 않고, 마우스가 올라가면 옆으로 비킨다.
  - `page_files.*`: 페이지로 만드는 파일(PDF, `.mhtml`, 그림). 다운로드 목록에 음수 번호로 들어간다. `edit_menu.*`: 입력칸의 오른쪽 버튼 메뉴.
  - 끌어 놓기는 `chrome.html`의 `bindDrops()`가 자리를 정하고 `drop()`이 연다. 어느 페이지에서 왔는지 모르므로 http(s)가 아니면 검색한다.
    끌고 온 파일의 경로는 페이지가 알 수 없어 `ChromeUiView::OnDragEnter`가 적어 둔다.
    창을 옮기는 자리(`.drag`)에는 아무것도 놓을 수 없다. 그래서 끌고 있는 동안 `carrying`으로 풀어 둔다(`thbCarrying`).
  - `page_script.*`: 렌더러에서 `ui/page/page.js`를 모든 웹 페이지에 넣고 `thb.page` 메시지로 주고받는다. Qt를 쓰지 않는다(맥 Helper에도 들어간다).
  - **에이전트 창**: 에이전트 탭(`BrowserTab::isAside()`)은 탭 줄·그룹·세션 저장·주소창 제안에 나오지 않고 툴바의 로봇 버튼으로 여는 패널에만 있다.
    - `BrowserTabs`에서 항상 목록 맨 뒤에 있고 활성 탭이 되지 않는다. 패널에서 고른 탭은 `asideTab()`, 화면에 보이는지는 `BrowserTab::inFront()`.
    - 뷰는 `content_` 안의 `aside_layer_`(틀 `agents.html` + 페이지 자리 `aside_pages_`)다. 여닫기는 이 층의 순서만 바꾼다.
      떼거나 크기를 바꾸면 에이전트의 화면 크기와 녹화가 흔들린다.
    - 열려 있는 동안의 단축키는 `runAsideShortcut()`이 패널의 탭에 적용한다. `Esc`는 페이지가 쓰지 않았을 때만 닫는다.
    - 창에 내 탭이 하나도 없게 되면 창을 닫지 않고 새 탭을 연다. 창을 닫으면 에이전트 탭은 다른 창으로 옮긴다.
    - 사용자가 에이전트 페이지에서 연 팝업은 패널 안에서 열리고 에이전트의 것이 아니다. "내 탭으로 옮기기"는 `bringBack()`이 한다.
  - `browser_tabs.*`: 한 창의 탭 목록·활성 탭·그룹·다운로드·찾기 상태와 시그널. 닫은 뒤 갈 탭은 `indexAfterClosing`이 정한다.
  - `control_server.*`: 유닉스 소켓 HTTP API. `GET/POST /tabs`, `/tabs/activate|close|move|group`, `/navigate`,
    `GET/POST /groups`, `/groups/update|close|ungroup`, `GET /settings`, `POST /settings/tabs-position`.
    `POST /tabs`는 기본으로 뒤에 연다(`"activate": true`로 앞에).
  - `cdp_server.*`: 유닉스 소켓 위 자체 WebSocket + CDP 서버. 탭마다 DevTools 에이전트 하나를 모든 클라이언트가 공유하고,
    `SendDevToolsMessage`로 원문을 그대로 중계한다. 다른 출처 iframe·워커는 자식 세션이다.
    - 탭 세션은 `IsAboutThePage()`가 허용한 도메인만 쓴다. `Target.*`을 그대로 넘기면 브라우저 UI와 시크릿 창까지 닿는다.
    - `Input.dispatchKeyEvent`에서 `nativeVirtualKeyCode`를 뺀다. 있으면 브라우저 단축키와 메뉴까지 눌린다.
    - `Runtime.enable` 전에 `Runtime.disable`을 먼저 보낸다(재접속 시 기본 컨텍스트 replay 보장).
    - `Target.attachedToTarget`을 `createTarget` 응답보다 먼저 보낸다.
    - 에이전트가 `Emulation.setDeviceMetricsOverride`로 정한 화면 크기는 창 배치가 바뀌면 풀린다. `onTabResized()`가 다시 걸고,
      그 사이의 녹화 프레임은 그림 크기를 보고 버린다(`dropFrame`). 프레임에 딸린 크기 정보는 그림보다 먼저 바뀌므로 믿지 않는다.
    - CDP로 연 탭은 에이전트 탭(`TabOptions.agent`)이다. 항상 뒤에서 그려지고 포커스를 받지 않는다.
    - 넘겨받기: 브리지가 `ThuthiBrowser.setAgentSession`으로 세션을 알리면 에이전트 창에 버튼이 나오고, 누르면
      `ThuthiBrowser.controlRequested`가 브리지로 간다. 사용자가 맡은 동안은 `BrowserTab::agentDriven()`이 false다.
      버튼은 크롬 UI에만 둔다. 페이지 위에 덧그리지 않는다.
  - `pb_bridge.*`: 설정에서 켜면 내장한 `agent/`를 프로필 폴더에 풀어 Node로 실행한다.
    stdin 파이프가 닫히면 브리지가 스스로 끝난다. stdout의 `[pb-bridge] status {json}` 줄을 읽어 설정 화면에 보여 준다.
  - `agent_files.*`: 그 파일들을 풀고, Node를 찾고, `~/.local/bin/parallel-browser` 명령과 Claude Code용 사용법을 설치·삭제한다.
    `installed-by: thuthi-browser`가 없는 파일은 우리 것이 아니므로 덮어쓰거나 지우지 않는다.
  - `phone_link.*`: 휴대폰 연결. Tailscale로만 직접 주고받는다. 다른 서버와 QR 코드는 쓰지 않는다. 규약은 `phone_link.h`에 있고
    폰의 `Link.kt`와 같아야 한다. 한쪽을 바꾸면 다른 쪽과 `tests/phone.py`도 바꾼다.
    - 폰이 연결된 동안만 자기 Tailscale 주소의 47815에서 듣는다. 같은 계정의 안드로이드 기기만 받고, 열쇠로 푼 `hello`가 먼저 와야 한다. 제어 소켓·CDP로 이어지는 길을 만들지 않는다.
    - 꼭 가야 하는 것은 `ack`가 올 때까지 보낸 쪽에 둔다(`keep`). 다시 이어지면 같은 번호로 다시 보낸다.
    - 열쇠는 `thuthi-link.json`(0600)에만 둔다. 상태 JSON·URL·로그에 넣지 않는다. 에이전트가 다루는 탭에는 연결 상태도 숨긴다.
  - `logins_sync.*`: 폰과 로그인 쿠키 주고받기. 규칙과 형식은 폰의 `SharedLogins.kt`와 같아야 한다.
    - 쿠키만 보고는 로그인인지 알 수 없다. 그래서 상대에게만 있는 HttpOnly 쿠키가 있고 여기 것이 빠짐없이 있을 때만 받는다. 이 규칙을 느슨하게 하면 로그인 안 한 쪽이 로그인한 쪽을 풀어 버린다.
    - 한 번 제안받은 것은 해시로 기억해 다시 받지 않는다(로그아웃이 되살아나지 않게). 쿠키 값은 링크 파일·상태 JSON·로그에 적지 않는다.
    - 로그인 함께 쓰기를 알리지 않고 연결한 옛 연결에서는 꺼져 있다. 폰의 원격 조종이 켜진 동안은 주고받지 않는다.
  - `tailnet.*`: 같은 Tailscale 계정의 기기 목록과, 폰과 연결하기. PC가 폰을 찾아가고 폰의 `Nearby.kt`가 답한다. 열쇠를 건넨 뒤는 `phone_link.*`가 맡는다.
    - 폰 앱은 자기 Tailscale 주소의 47815에서 듣는다. 앱이 화면에 있고 연결된 PC가 없을 때(또는 PC에 닿지 않는데 연결 화면을 보고 있을 때)만이다.
    - 내 계정의 기기만 찾아간다(같은 `UserID`, 공유받은 것과 태그 기기 제외). 폰은 계정을 확인할 길이 없으므로 사용자에게 한 번 묻는다. 묻지 않고 연결하게 바꾸지 않는다.
    - 연결되면 찾기를 멈춘다. 폰을 깨우는 일이므로 하루 뒤에는 간격을 늘린다. 앱이 화면에 있는 짧은 동안 닿아야 하므로 30초보다 늘리지 않는다. 사용자가 끊거나 거절하면 양쪽 다 자동 연결을 끈다.
    - 시험은 가짜 `tailscale`(PATH, `CB_TAILSCALE`)로 한다. 진짜를 쓰면 사용자의 폰을 두드린다. `CB_PHONE_PORT`, `CB_LINK_PORT`도 시험용이다.
  - `favorites_merge.*`: 즐겨찾기 합치기. PC에서만 하고 폰은 결과를 받는다. 정리·해시는 폰의 `SharedFavorites.kt`와 같아야 한다.
  - `url_util.*`: 주소창 입력 해석(주소/검색), 검색 URL.
  - `updater.*`: 자동 업데이트. `update.json`(서명)을 보고 받아 확인한 뒤, 브라우저가 끝나고 나서 앱 폴더와 자리를 바꾼다.
    - **앱의 자리와 서명을 바꾸지 않는다.** 방화벽·AppArmor·기본 브라우저·맥의 권한이 그것으로 앱을 알아본다. 바꾸면 사용자가 허용한 것이 모두 풀린다.
    - CI의 묶음(`-DTHB_SELF_UPDATE=ON`)만 스스로 업데이트한다. 직접 빌드한 것은 `CB_UPDATE_URL`이 있을 때만. 시험용: `CB_UPDATE_KEY`, `CB_UPDATE_EVERY_MS`, `CB_UPDATE_RESTART`.
    - 버전은 `VERSION` 파일 하나다. PC와 폰이 같이 쓴다.
    - 윈도우는 켜진 프로그램을 바꿀 수 없어서 `windows/update_helper.cpp`가 브라우저가 끝나기를 기다렸다가 바꾼다.
    - 맥의 키체인은 똑같은 빌드에만 쿠키 열쇠를 준다. 그래서 옛 버전이 지우고 새 버전이 다시 넣는다(`mac/cookie_key.*`).
- `ui/chrome/` — `scripts/embed-assets.py`가 C++ 헤더로 넣는다
  - `tokens.css`: 색·간격·모서리·높이·글자 크기·움직임(`--fast`, `--slow`, `thb-*`). 모든 페이지가 이 변수를 쓴다. 새 값을 직접 적지 않는다.
    - 움직임은 보이는 것만 바꾼다. 클릭할 자리는 바로 최종 위치여야 한다(닫히는 탭은 `leave()`의 복제본이 줄어든다). 끝나면 멈춘다.
    - 닫은 메뉴는 `kOverlayFade` 동안만 더 보인다. 그 사이 다른 것을 열면 곧바로 접는다.
  - `chrome.html`(탭 줄·툴바·찾기 막대·사이드바), `agents.html`(에이전트 창의 틀), `popup.html`(메뉴·패널·권한·로그인), `newtab.html`(바로 가기는 `UserData`의 `shortcuts`), `settings.html`, `error.html`.
  - 번역은 `popup.html`이 Chromium의 `Translator`로 한다. 나눠 보내고 되돌리는 일은 `page.js`가 한다. 처음에는 라이브러리를 받아야 해서 `updateTranslator`를 거친다.
  - 누르고 있는 동안에는 다시 그리지 않는다(`pressed`). 창의 `blur`만 듣고 입력칸의 `blur`는 듣지 않는다. 그것까지 들으면 입력한 뒤의 첫 클릭이 사라진다.
  - 되지 않은 일은 `attempt()`로 패널에 이유를 보여 준다. 할 수 없는 버튼은 `cannot()`으로 끈다. 콘솔에만 남기지 않는다.
  - 오버레이(`popup.html`)는 하나를 미리 만들어 1px로 접어 두고(`kOverlayFolded`) 다시 쓴다. `SetVisible(true)`나 재생성은 포커스를 빼앗는다.
- `scripts/thuthi-browser.mjs` — 제어 소켓 CLI (`tabs`, `open`, `activate`, `close`, `move`, `navigate`, `groups`, `group ...`, `layout`)
- `host/app/` — 리눅스 QML OSR 에디션 (`thuthi_browser_app`). Qt Quick 소프트웨어 scene graph,
  `CefRenderHandler` OSR, `CB_TAB_DISCARD_MS`(기본 60초) 백그라운드 탭 discard 동작.
  - QML은 창 생성 전 `qputenv("QT_QUICK_BACKEND", "software")` (기본값).
- `agent/` — 내장 parallel-browser. **폴더 전체를 실행 파일에 넣으므로 Node 내장 모듈만** 쓴다. 자세한 것은 `agent/README.md`.
  - 명령(`parallel-browser.mjs`) → 사용자만 여는 소켓(`/tmp/thuthi-browser-agents-<uid>`) → `runtime/daemon.js` → 같은 프로세스의 `bridge.mjs` → CDP·제어 소켓. TCP 포트를 열지 않는다.
  - `runtime/`의 `session.js`·`recorder.js`·`keys.js`·`owner.js`·`hints.js`는 thuthi-plugin에서 왔고 코드는 원본과 같다. 여기서 고치지 않는다.
    주석만 다르다. 이 저장소는 공개라서 다른 프로젝트 이름과 사용 기록을 뺐다. 다시 복사할 때도 뺀다.
  - `runtime/ffmpeg.js`: `recorder.js`가 ffmpeg에 주는 인자를 버전에 맞춘다. ffmpeg 7은 프레임을 읽은 시각을 무시해 움직임이 느리게 찍힌다.
  - 세션 = 에이전트 창 안의 탭 그룹. `tabId`는 숫자여야 한다(데몬이 `Number(tabId)`로 녹화 키를 만든다).
  - 플러그인도 설치된 PC에서는 `bridge.mjs`가 플러그인의 릴레이(`ws://127.0.0.1:9333/ext`, `PB_RELAY_URL`)에도 클라이언트로 붙는다. 다른 브라우저의 확장이 쓰고 있으면 양보한다. 내장 명령은 그와 상관없이 동작한다.
- `android/` — Android 앱 (`kr.thuthi.browser`, Kotlin, 시스템 WebView). `scripts/build-android.sh [release|debug|test]`로 Docker에서 빌드한다.
  - 탭·주소창 막대는 네이티브 View(`MainActivity`), 메뉴·패널은 `Panel`의 WebView 하나가 `ui/mobile/panel.html`로 그린다. 색과 간격은 `ui/chrome/tokens.css`.
  - 앱을 부르는 다리(`thbApp.call`)는 패널 WebView에만 있고 그 WebView는 우리 페이지 말고는 아무것도 열지 않는다. 웹 페이지가 뜨는 WebView에 다리를 달지 않는다.
  - `panel.html`은 두 층이다. 화면 전체를 쓰는 것은 `#page`, 바텀시트는 `#sheet`에 그린다. 시트가 떠 있는 동안 아래 페이지는 그대로 둔다(스크롤, 입력한 글). 지금 앞에 있는 것은 `front()`, 그 안의 칸은 `field(id)`로 찾는다.
  - 크기 조절은 글자만이 아니라 전체를 바꾼다. `textZoom`만 쓰면 여백과 그림이 그대로라 어긋난다.
    - 웹 페이지: `inject.js`가 페이지의 `<meta name=viewport>`를 배율에 맞게 다시 말한다. 화면에 맞추는 페이지는 폭 320까지만 커지고 나머지는 `textZoom`이 맡는다(그보다 좁으면 오른쪽이 잘리는 사이트가 많다). "PC 화면"의 폭 980도 여기서 정한다. 우리 페이지에는 `data-own`을 붙인다.
    - 패널: `thbState`가 자기 viewport를 바꾼다. 네이티브 막대: 크기를 `dp()`가 아니라 `bar()`로 적는다. 바뀌면 `buildBars()`가 다시 만든다.
  - "PC 화면"은 이름만 바꿔서는 안 된다. `m.naver.com` 같은 폰 전용 주소는 PC에도 폰 화면을 준다. 그래서 `addressFor()`가 `m.`을 뺀 주소로 가고,
    그런 주소가 없거나 다시 `m.`으로 돌려보내면 `goBackFrom()`·`phoneOnly`가 원래 주소로 되돌린다. 그 탭에서 연 탭도 PC 화면이다. 고치면 네 경우(폰 전용, 기억된 301, 되돌려 보냄, 404)를 다 본다.
  - 새 탭·오류 페이지는 `https://thuthi-browser.invalid/`이고 `Pages.kt`가 답한다. 시작 페이지가 앱에 부탁하는 것(`/type` 주소창 열기, `/shortcuts` 바로가기 편집)은
    우리 페이지에서 온 이동만 듣는다(`Urls.isOwn(view.url)`). 바로가기를 바꾸는 일은 패널에서만 한다.
  - `Gestures.kt`: 당겨서 새로 고침(`Pull`)과 주소 표시줄 쓸기(`SwipeBar`). 당기기는 페이지가 맨 위에서 더 갈 곳이 없을 때(`onOverScrolled`) 시작하고,
    손가락 아래가 목록·지도·시트가 아닌지 페이지에 한 번 묻는다. 페이지에 귀를 달지 않는다. 표시는 페이지 위의 네이티브 View다.
  - `SearchWords.kt`: 검색어 추천. 규칙은 PC의 `search_suggestions.*`와 같다(주소로 보이는 글과 시크릿 탭에서는 묻지 않는다, 쿠키 없음). `mayAsk()`를 바꾸면 PC도 바꾼다.
    추천이 떠 있는 동안 패널은 포커스를 받지 않는다. 받으면 주소창이 포커스를 잃어 누르기도 전에 목록이 사라진다.
    - 페이지는 한 덩어리로 오기도 한다. 귀를 달기 전에 이미 있던 `<meta name=viewport>`도 찾아야 한다. 놓치면 다 불러올 때까지 PC 폭(980)으로 보인다.
  - 탭 목록의 그림은 페이지가 멈췄을 때(`pictureSoon`) 찍어 `tab-pictures/`에 둔다. 탭을 떠날 때는 늦다. 시크릿 탭의 것은 파일로 남기지 않는다.
  - 닫은 탭은 `Tabs.closed`에 뒤로 가기 기록과 자리까지 남는다. 한 번에 닫은 것은 `step`이 같고 `undoClose()`가 함께 되돌린다. 시크릿 탭은 남기지 않는다.
  - 길게 누른 링크·이미지의 메뉴는 `MainActivity.linkMenu`가 만들고 패널(`link`)이 그린다. 복사·공유할 이미지는 `cacheDir/pictures`에 받는다. 시크릿 탭의 것은 시크릿 탭을 모두 닫을 때 지운다.
  - 상태(`thbState`)는 패널이 열려 있을 때만 간다. 시험에서 `S`를 읽으려면 패널을 먼저 연다.
  - `Vault.kt`는 `host/views/vault.*`와 파일 형식이 같다. 한쪽을 바꾸면 다른 쪽도 바꾼다. 안드로이드 키 저장소를 쓰지 않는다.
  - 하단 도구 모음의 버튼은 `Toolbar.kt`(이름)와 `panel.js`의 `PATHS`(아이콘)에 있다. 숨길 때 페이지 크기는 한 번만 바꾼다(`moveBars`).
  - 움직임은 `Motion`(네이티브)과 `panel.js`의 `move()`로만 한다. 애니메이션을 끈 폰에서는 멈춘다. 끝나면 아무것도 그리지 않아야 한다.
  - WebView는 0.4초 넘게 누른 것을 탭으로 치지 않는다. 그래서 `panel.js`의 `press`가 손을 뗄 때 대신 누른다. 버튼에 길게 누르기 뜻을 따로 붙이지 않는다.
  - `notice()`는 창에 있어 패널에 가린다. 패널이 열려 있으면 `thbSay`가 패널 아래쪽에 보여 준다.
  - 이동이 취소되거나 다운로드가 되면 `stayed()`가 주소를 지금 페이지 것으로 되돌린다.
  - 누르고 있는 동안 패널을 다시 그리면 탭이 사라진다. `render()`가 손을 뗄 때까지 미룬다(PC의 `popup.html`, `settings.html`도 같다).
  - `Updater.kt`: 같은 `update.json`을 본다. 설치 결과는 밖에서 부를 수 없는 `Updater$Answer`·`Updater$Report`만 받는다. `MainActivity`는 아무 앱이나 부를 수 있으므로 거기서 받지 않는다.
  - `ui/mobile/inject.js`가 `ui/page/page.js`를 감싼다. `page.js`를 바꾸면 PC와 폰 둘 다 확인한다.
  - 원격 조종은 `remote` 설정을 켰을 때만 되고, 그동안 금고는 잠긴다. `scripts/android-agents.mjs`가 adb로 WebView의 디버깅 소켓을
    받아 `agent/`가 아는 두 소켓(제어, CDP)으로 바꿔 준다. `agent/`는 폰을 모른다. 디버그 빌드는 WebView 디버깅이 늘 켜져 있다.
  - `android/signing.*`은 git에 넣지 않는다. 공개 저장소다.
- `packaging/` — 설치 프로그램. `install.sh`(맥·리눅스 한 줄 설치), `windows.iss`(Inno Setup), `mac-requirement.txt`(맥이 앱을 알아보는 서명. 바뀌면 `sign-mac.sh`가 멈춘다).
- `signing/` — 업데이트 서명 열쇠와 맥 인증서. git에 넣지 않는다. 잃어버리면 이미 설치한 사람에게 업데이트를 보낼 수 없다. `scripts/make-signing-keys.sh`가 만들었다.
- `scripts/release.sh <바뀐 점 파일>` — 배포. `VERSION`을 올려 커밋·푸시하고 돌린다. CI가 그 커밋의 데스크톱 묶음을 초안에 올리면, 여기서 폰 앱을 빌드하고 `update.json`을 서명해 공개한다.
- `scripts/try-update.mjs` — 설치한 브라우저가 실제로 업데이트되는지 본다. `later-version.mjs`가 만든 다음 버전으로 CI가 세 운영체제에서 돌린다. 맥은 `mac-permission.sh`로 권한이 남는지도 본다.
- `scripts/fetch-cef.sh <platform> [버전|latest]` — CEF minimal 배포판 받기. 기본은 `engine/engines.txt`에 있는 우리 엔진(SHA-256 고정), 거기 없으면 공식 158.0.7.
- `engine/` — CEF를 직접 빌드한다. 공식 빌드에는 H.264·AAC(웹 영상 대부분)가 없다. 자세한 것은 `engine/README.md`.
  - 특허 때문에 **푸는 부품이 든 것(`linux64`)은 배포하지 않는다.** 이 PC에서만 쓴다.
  - 윈도우·맥은 시스템이 푼다. H.264는 Chromium이 이미 그렇게 하고, AAC는 `patches/system_decoders.patch`가 한다.
  - 리눅스 배포용(`linux64-ffmpeg`)은 `libffmpeg.so`가 따로 있다. `packaging/get-codecs.sh`가 사용자의 PC에서 Canonical의 것을 받아 바꿔 넣는다.
    설치(`install.sh`), 업데이트(`updater.cpp`), 시작할 때(`linux_codecs.cpp`)가 같은 스크립트를 부른다. 엔진 버전을 올리면 `engine/find-codecs.py`로 숫자를 다시 뽑는다.
  - `engine/BUILD_NOW`를 바꿔 푸시하면 GitHub에서 빌드한다(8~20시간).
  - 엔진을 GitHub 릴리스에 올릴 때는 늘 `--prerelease --latest=false`다. 설치된 브라우저는 `releases/latest`에서 업데이트를 찾는다.
- `scripts/smoke.mjs <실행 파일>` — 묶은 브라우저를 따로 켜서 페이지가 도는지 본다. CI가 네 플랫폼에서 돌린다.
- `scripts/poc-cdp.mjs` — Playwright `connectOverCDP('ws+unix://...')` 점검.
- `tests/phone.py` — 시험용 폰.
- `tests/video/` — H.264·AAC 재생 시험 페이지. `ui_test.py`(`video_plays`)와 `smoke.mjs`가 연다.
- `tests/ui_test.py` — 실제 마우스·키보드로 하는 UI 회귀 시험 (Linux/X11).
- `.github/workflows/build.yml` — Linux/Windows/macOS(x64·arm64) 빌드·패키징, 리눅스에서 UI 시험.

## 주의사항

- `main` 진입점에는 `NO_STACK_PROTECTOR`를 둔다(서브프로세스 stack smashing 방지).
- CEF `IMPLEMENT_REFCOUNTING`을 QObject와 같이 쓰지 않는다. Release에서 `delete this`가 실행돼 댕글링이 생긴다.
- **탭 뷰 없애기**: 브라우저는 뷰가 뷰 트리의 일부로 지워질 때만 실제로 끝난다. 떼어 낸 뷰에 `CloseBrowser()`를 부르거나
  참조만 버리면 페이지가 계속 돈다. 부모에서 먼저 뗀 다음(`tabWillClose`/`tabWillDiscard`) `BrowserTab::destroyView()`로 닫는다.
- **포커스**: 어디에 타이핑되는지가 가장 깨지기 쉬운 부분이다. 아래를 바꾸면 `tests/ui_test.py`를 여러 번 돌린다.
  - `focus_content_`가 "포커스가 있어야 할 곳"이다(페이지 또는 크롬 UI). 옮길 때는 `focusContent()`/`focusAddress()`/`refocus()`만 쓴다.
  - `CefView::RequestFocus()`는 비동기다. 포커스를 가진 뷰를 먼저 숨기면 Tab 키로 옮긴 것처럼 처리되어 다음 페이지 입력칸이
    전체 선택되고, 다음 타이핑이 글을 덮어쓴다. 그래서 `hideInactiveTabs`를 포커스 이동 뒤로 미룬다.
  - 크롬 페이지에는 포커스 에뮬레이션(`KeepKeyboardReady`)을 켜 둔다. 스스로 포커스를 잃은 줄 모르므로 `thbBlur()`로 알린다.
  - 저절로 뜨는 오버레이(권한 요청, 다운로드 패널)는 포커스를 옮기지 않는다(`overlay_keeps_focus_`). 닫을 때 포커스가 거기 있었으면 `returnFocus()`로 되돌린다.
  - 패널이 일을 마치고 스스로 닫을 때는 `closePanel(종류)`를 쓴다. 그 사이 사용자가 다른 것을 열었을 수 있다.
  - 포커스를 주소창으로 보낼 때 페이지를 거쳐 가므로, `tabFocused`는 `chrome_asked_` 직후의 것을 무시한다.
- **비밀번호 금고**
  - 비밀번호는 상태 JSON·URL·로그에 넣지 않는다. 금고 작업은 POST 본문으로 받는다.
  - 채우기는 같은 출처의 프레임에만 한다. `page.js`가 `self.origin`을 다시 확인한다.
  - `/api/*`는 `thb://chrome/` 페이지의 스크립트 요청(`RT_XHR`)에만 답한다. 주소 이동은 아무 웹사이트나 리다이렉트로 만들 수 있다.
  - CDP로 명령을 한 번이라도 받은 탭은 끝까지 `driven()`이다. 심어 둔 스크립트가 남기 때문이다. 그런 탭과 에이전트 탭에서는
    우리 페이지의 API가 `navigate`·`newTab`·`theme`만 되고, 비밀번호를 채우지 않고, 설정은 새 탭에서 열린다.
  - 설정 화면이 있는 탭(`ofTheUser()`)은 CDP 목록에 없고 명령도 거절한다.
  - 시크릿 창에서는 저장하지 않는다. 창을 저장하는 코드는 시크릿 창의 탭 주소가 섞이지 않게 `geometryJson()`만 쓴다.
  - 파일 형식을 바꾸면 KDF 값까지 인증 데이터에 들어가는지 확인한다.
- `CefV8Value::CreateFunction`에 빈 이름을 주면 아무것도 만들어지지 않는다.
- 팝업은 기본 허용이다(설정 `blockPopups`). Chromium 자체 차단은 콘텐츠 설정 `POPUPS`로 함께 바꾼다.
- 탭 재우기는 기본 꺼짐이다(뒤로 가기 기록이 사라진다). 재생 중·글 입력·다운로드·팝업 연 탭·CDP에 붙은 탭·에이전트 탭은 재우지 않는다.
- `thb://chrome`은 내부 전용 커스텀 스킴이다(TCP 포트 아님). `STANDARD|SECURE|DISPLAY_ISOLATED|CORS_ENABLED|FETCH_ENABLED`로
  등록한다. 리소스 응답은 `SetMimeType("text/html")`로 주고 `Content-Type` 헤더를 중복 지정하지 않는다.
- 크롬 페이지의 `/api/*` 요청은 IO 스레드에서 오므로 모델/창 조작은 반드시 `RunOnUiThreadSync`로 UI 스레드에서 실행한다.
  리소스 핸들러의 `Read`는 마지막 청크에서도 `true`를 반환하고 다음 호출에서 `false`(bytes_read=0)로 끝내야 한다.
- 쿠키는 다른 Chromium 브라우저처럼 OS 키링의 열쇠로 암호화한다(비밀번호 금고와는 별개다). 키링이 없으면 Chromium이 `basic`으로 바꾼다.
  - 키링이 있다가 없어지면 그때까지의 쿠키가 지워진다. 같은 프로필을 키링이 없는 환경(Xvfb, SSH)에서 열지 않는다.
  - 키링이 응답하지 않으면 첫 페이지가 약 25초 늦는다. `--password-store=basic`으로 피할 수 있다.
  - 시험은 세션 버스를 끄고 돌려 사용자의 키링에 닿지 않게 한다(`DBUS_SESSION_BUS_ADDRESS=disabled:`).
- `CdpServer`는 스레드 안전을 가정하지 않는다. 모든 CEF·소켓 콜백은 Qt 메인 스레드(= CEF UI 스레드)에서 처리한다.
  `CefShutdown()` 전에 `PbBridge::shutdown()`과 `CdpServer::shutdown()`을 부른다.
- 플러그인의 릴레이로 시험할 때는 사용자의 데몬(9333/9336)에 붙지 않게 전용 포트를 쓴다:
  `PC_RELAY_PORT=9433 PC_CTRL_PORT=9436` + `PB_RELAY_URL=ws://127.0.0.1:9433/ext`. 릴레이가 필요 없으면 `PB_RELAY_URL=ws://127.0.0.1:1/ext PC_CTRL_PORT=1`.
- macOS: `mac/application_mac.mm`이 `NSApplication`(`CefAppProtocol`)과 메뉴를 만든다. ⌘ 단축키는 메뉴에만 있다(CEF 단축키에는 ⌘이 없다).
  `kShortcuts`를 바꾸면 메뉴도 바꾼다. Qt는 CoreFoundation 디스패처로 같은 루프에 붙는다. CEF 라이브러리를 불러오기 전에는 CEF 함수를 부르지 않는다.
- Windows: 샌드박스 때문에 본체는 `thuthi_browser_views.dll`이고, 같은 이름의 exe는 CEF의 `bootstrap.exe`에 아이콘만 바꾼 것이다.
- Windows·macOS는 이 PC에서 돌려 볼 수 없다. CI의 `scripts/smoke.mjs`(페이지, 샌드박스, 휠 버튼, 기본 키)와 화면 사진(`started-*`)으로 확인한다.

## 검증

```bash
# UI 회귀 시험. 시험마다 별도 Xvfb·프로필·소켓을 쓰므로 실행 중인 브라우저를 건드리지 않는다.
# 필요: xvfb xdotool xfwm4 x11-utils dbus, 글꼴 DejaVu Sans와 Noto Sans CJK(없으면 버튼 위치가 달라져 클릭이 빗나간다)
tests/ui_test.py [--binary 경로] [--jobs N] [--shots 폴더] [이름 ...]

# 직접 띄워 볼 때도 소켓과 프로필을 나눈다
DISPLAY=:98 CB_PROFILE_DIR=/tmp/p CB_CONTROL_SOCKET=/tmp/p.ctl CB_CDP_SOCKET=/tmp/p.cdp \
  ./build/host/poc/Release/thuthi_browser_views https://example.com
curl -s --unix-socket /tmp/p.ctl http://localhost/tabs

# Playwright 연결 (브라우저 실행 중)
node scripts/poc-cdp.mjs

# 탭 그룹 / 탭 스트립 위치 CLI
node scripts/thuthi-browser.mjs open https://example.org
node scripts/thuthi-browser.mjs group create --title 작업 --color blue --tabs 1,2
node scripts/thuthi-browser.mjs group collapse 1
node scripts/thuthi-browser.mjs layout left      # 상단/왼쪽 전환 (또는 --tabs=left, CB_TABS_POSITION=left)

# 내장 parallel-browser. 브라우저를 CB_PARALLEL_BROWSER=1 로 띄우고 같은 소켓 변수를 준다.
CB_CONTROL_SOCKET=/tmp/p.ctl CB_CDP_SOCKET=/tmp/p.cdp node agent/parallel-browser.mjs nodejs <<'EOF'
const s = await session('check');
await s.goto('https://example.com');
out({ title: await s.title() });
await s.close();
EOF
```

## 빌드와 용량 (이 PC)

공통 규칙은 `~/.claude/CLAUDE.md` 에 있다.

- C++ 는 로컬, 안드로이드 앱은 Docker 다. `scripts/build-android.sh` 는 공용 이미지 `ntfy-android-builder` 가 있으면 그것을 쓴다
- `.docker-gradle-cache` 는 USB 하드(`~/mnt/cache/gradle/thuthi-browser`)를 가리키는 링크다. 폴더로 바꾸거나 내용을 복사하지 않는다. 하드가 빠져 있으면 빌드가 오류로 멈춘다
- 에뮬레이터, SDK, 시험용 빌드 폴더는 `/tmp` 가 아니라 `~/mnt/cache/tmp` 에 만들고 끝나면 지운다
- `build/` 는 실행 중인 브라우저가 쓴다. 지우기 전에 `pgrep -f thuthi-browser/build` 로 확인한다
- `android/signing.*` 는 git 에 없다. 매일 밤 `~/mnt/backup/code-backup` 에 백업된다
- JS 는 pnpm 만 쓴다
