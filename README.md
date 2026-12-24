# thuthi-browser

확장 프로그램 없이 병렬 브라우저 에이전트를 쓸 수 있는 가벼운 데스크톱 브라우저.
CEF(Chromium 158) 위에 네이티브 창과 HTML/CSS 크롬 UI, 자체 제어 API와 CDP 서버를 얹었다.

- 엔진: CEF 158.0.7 (Chromium 158.0.8127.108) minimal
- 창: CEF Views. 화면은 `thb://chrome` 페이지(HTML/CSS/JS). Qt는 Core/Network만 쓴다
- 에이전트: parallel-browser CLI/데몬이 확장 없이 이 브라우저의 탭을 조작한다
- TCP 포트를 열지 않는다. 제어와 CDP 모두 유닉스 소켓 / Windows named pipe

## 빌드와 실행

CMake 3.21+, Ninja, C++20 컴파일러, Qt6 Core/Network가 필요하다.

```bash
scripts/fetch-cef.sh linux64      # macosx64 / macosarm64 / windows64 / windows32
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DUSE_SANDBOX=OFF
ninja -C build thuthi_browser_views
scripts/strip-runtime.sh          # 리눅스: libcef.so 디버그 정보 제거 (1.4GB → 461MB)

./build/host/poc/Release/thuthi_browser_views https://example.com
```

| 플랫폼 | 출력 | 상태 |
| --- | --- | --- |
| Linux x64 | `build/host/poc/Release/thuthi_browser_views` | 빌드·실행·UI 시험 통과 |
| Windows | `build/host/views/Release/thuthi_browser_views.exe` | 코드와 CI 설정만 있음. 빌드·실행 미검증 |
| macOS | `build/host/views/Release/thuthi_browser_views.app` | 코드와 CI 설정만 있음. 빌드·실행 미검증 |

`fetch-cef.sh`는 검증한 CEF 버전을 고정해서 받는다. 최신판은 `fetch-cef.sh linux64 latest`.

### 실행 옵션

| 옵션 | 뜻 |
| --- | --- |
| `URL ...`, `--open=a,b` | 열 페이지. 있는 파일 경로도 된다. 이미 실행 중이면 그 창에 탭으로 열린다 |
| `--tabs=top\|left`, `CB_TABS_POSITION` | 탭 위치 |
| `CB_PROFILE_DIR` | 프로필 폴더 |
| `CB_PARALLEL_BROWSER=0\|1` | parallel-browser 연결을 이번 실행만 끄거나 켠다 |
| `CB_TAB_DISCARD_MS` | 보지 않은 탭을 재울 때까지의 시간. `0`은 재우지 않음 |
| `CB_DISABLE_GPU=1` | GPU 없는 환경용 |
| `CB_SINGLE_PROCESS=1` | 실험용. 크래시 격리가 없어진다 |

프로필은 `CB_PROFILE_DIR` → 현재 폴더의 `profile-app`(이미 있을 때만) → 사용자 데이터 폴더
(리눅스 `~/.local/share/thuthi-browser`) 순서로 정한다.

## 기능

- 탭: 그룹(색·이름·접기), 드래그 정렬, 위/왼쪽 배치, 닫은 탭 다시 열기, 이전 탭·창 크기 복원, 오래 안 쓴 탭 재우기(선택)
- 주소창 검색(Bing/Google/네이버), 즐겨찾기, 방문 기록, 작업 공간, 다운로드
- 페이지 내 찾기, 확대/축소, 전체 화면, PDF로 저장, 개발자 도구
- 권한 요청, HTTP 로그인, 멈춘 페이지 복구
- 팝업(`window.opener` 유지)은 새 탭으로 열린다. 기본은 허용이고, 설정의 **팝업 차단**을 켜면 클릭 없이 열리는 것만 막는다
- 없는 것: 확장 프로그램(CEF minimal에 API가 없음), 여러 창(Ctrl+N), MS 계정, Copilot

주요 단축키: `Ctrl+T/W/Shift+T`, `Ctrl+Tab`, `Ctrl+1..9`, `Ctrl+L`, `Ctrl+F`, `Ctrl+R`, `Ctrl+P`, `Ctrl+J`,
`Ctrl+ +/-/0`, `Alt+←/→`, `F5`, `F11`, `F12`, `Ctrl+Shift+W`.

## parallel-browser

설정 → 에이전트에서 **parallel-browser 연결**을 켠다(기본 꺼짐). Node.js가 필요하다. 브라우저가
내장한 브리지(`scripts/pb-bridge.mjs`)를 직접 실행하고, 브라우저가 끝나면 함께 끝난다.

에이전트 세션은 탭 그룹이 되고 항상 뒤에서 열린다. 사용자의 포커스와 입력을 가져가지 않는다.
에이전트 탭을 보고 있으면 툴바에 세션 이름·상태와 **내가 하기** 버튼이 나온다(페이지에는 아무것도 덧그리지 않는다).
누르면 에이전트가 멈추고 권한 요청·확인 창·파일 선택이 사용자에게 온다. **돌려주기**를 누르면 이어서 작업한다.
에이전트가 먼저 넘기면(`handOff`) 이유가 툴바에 뜨고 탭 그룹에 테두리가 생긴다. 탭·그룹 오른쪽 클릭 메뉴로도 할 수 있다.

다른 브라우저의 확장이 릴레이를 이미 쓰고 있으면 양보하고 설정에 그 사실을 표시한다.

## 제어 API와 CDP

```bash
node scripts/thuthi-browser.mjs --help
node scripts/thuthi-browser.mjs open https://example.org     # 뒤에 열린다
node scripts/thuthi-browser.mjs group create --title 작업 --color blue --tabs 1,2

curl -s --unix-socket /tmp/thuthi-browser-control-$(id -u) http://localhost/tabs
node scripts/poc-cdp.mjs     # Playwright connectOverCDP('ws+unix://...') 점검
```

## 시험

```bash
tests/ui_test.py                       # 전부 (약 40초)
tests/ui_test.py find menu             # 골라서
tests/ui_test.py --shots /tmp/shots    # 실패한 화면 저장
```

실제 마우스와 키보드 입력으로 브라우저를 조작한다. 시험마다 별도의 Xvfb 화면, 프로필, 소켓을 쓰므로
사용 중인 브라우저에 영향을 주지 않는다. `xvfb xdotool xfwm4 x11-utils dbus`가 필요하다.

## 폴더

- `host/views/` 브라우저 본체 (Linux/Windows/macOS 공통)
- `ui/chrome/` 크롬 UI, 새 탭·설정·오류 페이지. 빌드할 때 실행 파일에 들어간다
- `scripts/` CLI, 브리지, CEF 내려받기, 점검 스크립트
- `tests/` UI 시험
- `host/app/`, `host/poc/` 리눅스 전용 초기 시제품 (QML, 최소 실행)
- `docs/` 초기 실측 기록

## 측정값 (2026-12-24, Linux x64, 로컬 페이지, PSS 합계)

| | 1탭 | 5탭 | 가만히 둘 때 CPU |
| --- | --- | --- | --- |
| 현재 | 378MB | 412MB | 1% 미만 |
| 이전 (c7bb78f) | 366MB | 416MB | 107% |

## 남은 일

- Windows/macOS 실제 빌드와 실행 확인. macOS는 Cocoa 이벤트 루프 통합 포함
- CEF 샌드박스 켜기 (`USE_SANDBOX=OFF`로 빌드한다)
- 여러 창
- Android: Kotlin + 시스템 WebView 셸
