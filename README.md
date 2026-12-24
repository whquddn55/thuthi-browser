# thuthi-browser

확장 없이 병렬 브라우저 에이전트 기능을 브라우저에 내장하는 프로젝트.
CEF(Chromium 158) + C++ 네이티브 호스트 + QML 네이티브 UI를 목표로 한다.

## 방향 (2026-12-22 결정)

- 엔진: CEF 158.0.7 (Chromium 158.0.8127.108) minimal
- 데스크톱 UI: Qt Quick (QML) 네이티브, 웹 UI 렌더러 없음
- Android: Kotlin + 시스템 WebView 셸 (추후)
- 에이전트 기능: parallel-browser 확장이 하던 일(전용 창, 세션 탭 그룹, CDP 제어, 기록, 가드)을 CEF 호스트가 직접 소유
- Playwright: CEF의 CDP 엔드포인트로 `connectOverCDP`, 부족한 browser-level 명령은 호스트의 CDP 게이트웨이로 보완
- 메모리: 비활성 탭 discard, 렌더러 프로세스 수 제한, 불필요 Chromium 기능 제거

## 폴더

- `host/poc/` CEF 최소 실행 확인용 POC (cefreference의 cefsimple 기반)
- `third_party/cef/` CEF 158 minimal 리눅스 x64 배포판 (1.6GB, git에 넣지 않음)
- `scripts/` 검증 스크립트
- `docs/` 결정과 실측 기록
- `build/` CMake/Ninja 빌드 출력

## POC 실행

```bash
# 빌드 (이미 되어 있으면 생략)
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DUSE_SANDBOX=OFF
ninja -C build -j8

# 실행 (X 디스플레이 필요. 이 환경은 :99)
cd build/host/poc/Release
DISPLAY=:99 ./cef_poc --url=https://example.com

# 다른 터미널에서 Playwright 접속 확인
node scripts/poc-cdp.mjs
```

## 현재 상태 (2026-12-22)

- [x] CEF 158 최소 앱 빌드, X11에서 실행, CDP 엔드포인트 열림
- [x] Playwright `connectOverCDP`로 기존 탭 접속, `evaluate` 동작
- [x] QML 네이티브 셸(`host/app/`) + CEF OSR 콘텐츠 렌더링, 주소창 이동
- [x] CDP 게이트웨이 프로토타입(`scripts/cdp-gateway.mjs`)으로 Playwright `ctx.newPage()`/`goto`/`close` 통과
- [x] `NO_STACK_PROTECTOR`를 `main`에 적용해 서브프로세스 stack smashing 제거
- [x] 다중 탭 UI (탭 스트립, 활성/닫기/새 탭) + 백그라운드 탭 discard(재생성)
- [x] 호스트 제어 API: Unix 도메인 소켓 / Windows named pipe (TCP 포트 없음)
- [x] 탭 그룹(색·제목·접기·닫기·해제) + 탭 스트립 상단/왼쪽 전환 — 제어 API, CLI(`scripts/thuthi-browser.mjs`)
- [x] Edge 스타일 크롬 UI — HTML/CSS/JS(`thb://chrome` 스킴, `CefBrowserView`)로 탭/툴바/주소창/그룹/세로 탭/새 탭 페이지/창 컨트롤 구현
- [x] Linux X11 프레임리스 창(자체 타이틀바) + HTML 타이틀바 드래그/더블클릭 최대화
- [x] Edge 메뉴/패널 동작 구현: 즐겨찾기(★ 토글·영속화), 방문 기록, 작업 공간 저장/열기, 설정 페이지,
      다운로드 저장·목록, 확대/축소/전체 화면, 페이지 정보, 탭/그룹 우클릭 메뉴(그룹 색/이름/접기/해제/닫기),
      탭 드래그 재정렬, 전역 단축키
- [x] 페이지 내 찾기(Ctrl+F, 하이라이트·개수·다음/이전) + 인쇄(Ctrl+P → PDF 저장) — MS 계정 인증·Copilot Chat은 제외
- [x] Playwright `newPage`/`closeTarget` → 호스트 탭 생성/닫기 (CDP 게이트웨이 프로토타입)
- [x] CDP 게이트웨이를 C++ 호스트 안으로 내장 (CEF per-browser DevTools API), Unix 소켓으로 서빙
- [x] Playwright `connectOverCDP('ws+unix:///tmp/thuthi-browser-cdp-<uid>:/devtools/browser')`로 포트 없이 접속, `newPage`/`closeTarget`이 호스트 탭 생성/닫기
- [x] CEF Views 에디션(`thuthi_browser_views`): Qt GUI 제거, 네이티브 Views UI + CefBrowserView → 1탭 326~327MB (Edge 444~529MB, Qt 에디션 370MB)
- [ ] Views 에디션 백그라운드 탭 discard (버그로 비활성화 중)
- [x] parallel-browser 브리지 (`scripts/pb-bridge.mjs`): 확장 없이 parallel-browser CLI/데몬이 우리 브라우저의 CDP 유닉스 소켓을 구동 (session/goto/evaluate/close + 녹화 record.start/stop 검증)
- [x] 메모리 기본 최적화 (Qt 소프트웨어 scene graph, CEF --disable-gpu 기본, libcef strip)
- [x] 크래시 격리·GPU 가속 유지 기본값: 멀티프로세스, GPU 켬, 탭별 렌더러, discard 60초 → 1탭 370MB / 5탭+discard 369MB
- [x] Edge 대비 메모리 우위 확인 (격리 사본 Edge 1탭 444~529MB / 5탭 503~589MB vs 우리 370MB / 369MB, PSS 기준)
- [x] 옵션: `CB_DISABLE_GPU=1`(-21MB), `CB_SINGLE_PROCESS=1`(실험용, 크래시 격리 없음)
- [ ] macOS/Windows 빌드, Android WebView 셸

## 앱 실행

```bash
# 빌드 후
cd build/host/poc/Release          # 런타임 파일을 공유하는 출력 폴더
DISPLAY=:99 ./thuthi_browser_app --open=https://example.com
# 기본: 멀티프로세스(탭별 렌더러, 크래시 격리) + GPU 켬 + Qt 소프트웨어 scene graph
# CB_DISABLE_GPU=1 로 GPU 끔(-21MB), CB_SINGLE_PROCESS=1 은 실험용(크래시 격리 없음)
# 빌드 후 scripts/strip-runtime.sh 로 libcef.so 디버그 정보 제거 (1.4GB -> 461MB)
# TCP 포트 없음.
# 제어 API: /tmp/thuthi-browser-control-<uid> (Unix 도메인 소켓, Windows는 named pipe)
# CDP API:  /tmp/thuthi-browser-cdp-<uid>     (Playwright용 WebSocket-over-Unix)

# 탭 제어
curl -s --unix-socket /tmp/thuthi-browser-control-$(id -u) http://localhost/tabs
curl -s --unix-socket /tmp/thuthi-browser-control-$(id -u) -X POST http://localhost/tabs -d '{"url":"https://example.org"}'

# 탭 그룹 / 탭 스트립 위치 (CLI)
node scripts/thuthi-browser.mjs group create --title 작업 --color blue --tabs 1,2
node scripts/thuthi-browser.mjs layout left
node scripts/thuthi-browser.mjs --help

# Playwright (포트 없이 Unix 소켓으로 접속)
node scripts/poc-cdp.mjs
# 스크립트 내부: chromium.connectOverCDP('ws+unix:///tmp/thuthi-browser-cdp-<uid>:/devtools/browser')
```

## 크로스플랫폼 빌드 (CEF Views 에디션)

`host/views`가 맥/윈도우/리눅스 공통 에디션이다. 각 OS에서 맞는 CEF 배포판을 받아 빌드한다.

```bash
# 1) 해당 플랫폼의 CEF minimal 배포판 받기 (최신 stable 자동 선택)
scripts/fetch-cef.sh linux64      # 또는 macosx64 / macosarm64 / windows64 / windows32

# 2) 빌드 (Qt6 Core/Network 필요)
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DUSE_SANDBOX=OFF
ninja -C build thuthi_browser_views
```

- Linux: `build/host/views/Release/thuthi_browser_views`
- Windows: `build/host/views/Release/thuthi_browser_views.exe` (`wWinMain` 엔트리, named pipe `\\.\pipe\thuthi-browser-control|thuthi-browser-cdp`)
- macOS: `build/host/views/Release/thuthi_browser_views.app` (CEF framework + Helper 앱 5종 번들, `mac/Info.plist.in`, `helper-Info.plist.in`, `process_helper_mac.cc`)
- QML 에디션(`host/app`)과 POC(`host/poc`)는 리눅스 전용 프로토타입이라 리눅스에서만 빌드된다.

### 플랫폼별 상태

- Linux x64: 기본 빌드·실행·CDP·Playwright·parallel-browser 브리지 검증 완료.
- Windows/macOS: CMake 분기, 엔트리 포인트(`wWinMain`, `CefScopedLibraryLoader`), 번들/헬퍼, 소켓/브리지 경로를 추가했으나 **이 리눅스 머신에서는 실제 빌드·실행 검증을 못 했다.** 특히 macOS는 Cocoa `NSApplication`(CefAppProtocol) 이벤트 루프 통합을 맥에서 검증해야 한다. Windows CEF/Qt 툴체인으로 빌드 검증이 다음 단계다.
