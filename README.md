# thuthi-browser

확장 프로그램 없이 병렬 브라우저 에이전트를 쓸 수 있는 가벼운 데스크톱 브라우저.
CEF(Chromium 158) 위에 네이티브 창과 HTML/CSS 크롬 UI, 자체 제어 API와 CDP 서버를 얹었다.

- 엔진: CEF 158.0.7 (Chromium 158.0.8127.108) minimal
- 창: CEF Views. 화면은 `thb://chrome` 페이지(HTML/CSS/JS). Qt는 Core/Network만 쓴다
- 에이전트: parallel-browser를 내장했다. 플러그인·확장 없이 에이전트가 이 브라우저의 탭을 조작한다
- 웹페이지는 샌드박스 안에서 돈다(리눅스는 사용자 네임스페이스를 쓸 수 있을 때). 설정 → 정보에 상태가 나온다
- TCP 포트를 열지 않는다. 제어와 CDP 모두 유닉스 소켓 / Windows named pipe

## 설치

[Releases](https://github.com/whquddn55/thuthi-browser/releases/latest)에 있다.

| 기기 | 파일 | 설치 |
| --- | --- | --- |
| Windows 10·11 (64비트) | `thuthi-browser-windows-setup.exe` | 받아서 연다. "Windows의 PC 보호"가 나오면 **추가 정보 → 실행** |
| Mac (M1 이후) | `thuthi-browser-macos-arm64.dmg` | 열어서 **Applications**로 끌어 넣는다. 처음 열 때 막히면 **시스템 설정 → 개인정보 보호 및 보안 → 그래도 열기** |
| Mac (Intel) | `thuthi-browser-macos-x64.dmg` | 위와 같다 |
| Linux (64비트) | 아래 명령 한 줄 | 프로그램 목록에 생긴다 |
| Android 10 이상 | `thuthi-browser-android.apk` | 폰에서 받아 연다 |

Mac과 Linux는 터미널에 이 한 줄이면 된다. Mac에서도 경고가 나오지 않는다. 지울 때는 끝의 `sh`를 `sh -s -- --remove`로 바꾼다.

```bash
curl -fsSL https://github.com/whquddn55/thuthi-browser/releases/latest/download/install.sh | sh
```

경고가 나오는 것은 유료 개발자 인증서로 서명하지 않았기 때문이다. 처음 설치할 때만 나온다.

### 자동 업데이트

새 버전이 나오면 뒤에서 미리 받아 두고, 브라우저를 닫거나 **업데이트 → 다시 시작**을 누를 때 바꾼다. 열린 탭은 돌아온다.
설정 → 정보에서 지금 확인하거나 끌 수 있다.

- 허용해 둔 권한은 업데이트해도 남는다. 항상 같은 자리, 같은 서명으로 바꾸기 때문이다(방화벽, 기본 브라우저, 마이크·카메라, 로그인 쿠키)
- 폰은 와이파이에서 받아 두고, 밤에 충전하는 동안 바꾼다. 처음 한 번만 폰 설정에서 **이 출처 허용**을 켠다. Android 11 이하는 매번 한 번 누른다. 직접 **업데이트**를 누르면 앱이 닫히므로 다시 연다
- 서명이 맞지 않는 파일은 쓰지 않는다. 서명 열쇠는 GitHub에 없다
- Mac에서 0.4.0을 쓰고 있었다면 이번에 한 번만 권한을 다시 묻고 사이트에 다시 로그인해야 한다. 0.4.0은 서명이 없었다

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
| Linux x64 | `build/host/poc/Release/thuthi_browser_views` | 빌드·실행·UI 시험 |
| Windows | `build/host/views/Release/thuthi_browser_views.exe` | CI에서 빌드하고 켜서 페이지와 기본 키를 확인 |
| macOS | `build/host/views/Release/thuthi_browser_views.app` | CI에서 빌드하고 켜서 페이지와 기본 키를 확인 |

`fetch-cef.sh`는 검증한 CEF 버전을 고정해서 받는다. 최신판은 `fetch-cef.sh linux64 latest`.

### 실행 옵션

| 옵션 | 뜻 |
| --- | --- |
| `URL ...`, `--open=a,b` | 열 페이지. 있는 파일 경로도 된다. 이미 실행 중이면 그 창에 탭으로 열린다 |
| `--new-window`, `--private-window` | 새 창 / 시크릿 창으로 연다 |
| `--tabs=top\|left`, `CB_TABS_POSITION` | 탭 위치 |
| `CB_PROFILE_DIR` | 프로필 폴더 |
| `CB_PARALLEL_BROWSER=0\|1` | parallel-browser를 이번 실행만 끄거나 켠다 |
| `CB_TAB_DISCARD_MS` | 보지 않은 탭을 재울 때까지의 시간. `0`은 재우지 않음 |
| `CB_DISABLE_GPU=1` | GPU 없는 환경용 |
| `CB_UPDATE_URL` | 새 버전을 물어볼 곳. 직접 빌드한 것은 이것이 있을 때만 업데이트한다 |
| `CB_NO_SANDBOX=1` | 페이지 샌드박스를 끈다. 문제를 찾을 때만 쓴다 |
| `CB_SINGLE_PROCESS=1` | 실험용. 크래시 격리가 없어진다 |

프로필은 `CB_PROFILE_DIR` → 현재 폴더의 `profile-app`(이미 있을 때만) → 사용자 데이터 폴더
(리눅스 `~/.local/share/thuthi-browser`) 순서로 정한다.

## 기능

- 탭: 그룹(색·이름·접기), 고정, 음소거와 소리 표시, 드래그 정렬, 위/왼쪽 배치, 이전 탭·창 크기 복원, 오래 안 쓴 탭 재우기(선택)
- 탭 찾기: 모든 창의 탭과 최근에 닫은 탭을 이름으로 찾기, 닫은 탭은 있던 자리에 다시 열기, 다른 탭·오른쪽 탭 한꺼번에 닫기, 모든 탭 즐겨찾기
- 끌어 놓기: 링크·글·파일을 탭 줄(새 탭), 탭(그 탭), 주소창(보던 탭), 즐겨찾기 막대에 놓기
- 휠 버튼(또는 Ctrl+클릭)으로 뒤에 새 탭 열기: 링크, 즐겨찾기, 방문 기록, 주소창 제안, 뒤로·앞으로·새로 고침 버튼. Shift+클릭은 새 창
- 뒤로·앞으로 버튼을 길게(또는 오른쪽 버튼으로) 누르면 갈 수 있는 페이지 목록
- 링크에 마우스를 올리면 왼쪽 아래에 주소 표시
- 창: 여러 창, 시크릿 창(기록·쿠키·비밀번호를 남기지 않는다), 탭을 끌어 새 창으로 떼어 내거나 다른 창으로 옮기기
- 주소창: 검색(기본은 Google. 네이버, Bing으로 바꿀 수 있다), 즐겨찾기·기록·열린 탭 자동완성, 붙여넣고 이동
- 검색어 자동 완성: 검색어를 치는 동안 이어질 말을 검색 엔진에서 받는다. **친 글자가 검색 엔진으로 간다.** 주소로 보이는 것과 시크릿 창에서 친 것은 보내지 않고, 쿠키도 보내지 않는다. 설정 → 검색과 번역에서 끈다
- 새 탭의 바로 가기: 추가, 수정, 끌어서 순서 바꾸기 (12개까지)
- 즐겨찾기: 막대, 폴더, HTML 파일 가져오기(Firefox·Safari는 HTML로 내보내서)
- Edge/Chrome 등에서 가져오기([아래](#다른-브라우저에서-가져오기)): 즐겨찾기, 방문 기록, 저장한 비밀번호, 로그인 상태
- 비밀번호 저장과 채우기([아래](#비밀번호)). 로그인 칸을 누르면 저장한 계정이 바로 아래에 나온다
- 방문 기록·쿠키·캐시 지우기, 사이트마다 권한 정하기와 데이터 지우기
- 다운로드: 폴더 고르기, 저장할 위치를 매번 묻기, 멈추기·이어 받기, 다시 받기
- 화면 캡처(보이는 부분, 페이지 전체), 페이지 저장(`.mhtml` 한 파일), 이미지 복사, 이미지로 검색(Google 렌즈)
- 웹 영상(H.264, AAC): Windows와 Mac은 시스템의 재생 기능을 쓴다. Linux는 설치할 때 재생 부품(1.2MB)을 Canonical의 서버에서 받는다
- 동영상 메뉴: 작은 창으로 띄우기, 반복 재생, 저장. 맞춤법 검사와 고칠 말 제안(영어)
- 어두운 테마(시스템/밝게/어둡게), 페이지 번역(이 컴퓨터 안에서. 언어마다 처음 한 번 모델을 내려받는다)
- 작업 공간
- 페이지 내 찾기, 확대/축소, 전체 화면, PDF로 저장, 개발자 도구
- 권한 요청, HTTP 로그인, 멈춘 페이지 복구
- 팝업(`window.opener` 유지)은 새 탭으로 열린다. 기본은 허용이고, 설정의 **팝업 차단**을 켜면 클릭 없이 열리는 것만 막는다
- 없는 것: 확장 프로그램(CEF minimal에 API가 없음), 종이 인쇄(PDF 저장만), 기기 간 동기화, MS 계정, Copilot

주요 단축키: `Ctrl+T/W/Shift+T`, `Ctrl+Tab`, `Ctrl+1..9`, `Ctrl+L`, `Ctrl+F`, `Ctrl+R`, `Ctrl+P`, `Ctrl+J`,
`Ctrl+ +/-/0`, `Alt+←/→`, `F5`, `F11`, `F12`, `Ctrl+Shift+W`, `Ctrl+N`, `Ctrl+Shift+N`(시크릿), `Ctrl+M`(음소거),
`Ctrl+D`, `Ctrl+Shift+B`(즐겨찾기 막대), `Ctrl+Shift+L`(비밀번호 채우기), `Ctrl+Shift+Delete`(기록 지우기),
`Ctrl+Shift+E`(탭 찾기), `Ctrl+Shift+PgUp/PgDn`(탭 옮기기), `Ctrl+Shift+D`(모든 탭 즐겨찾기), `Ctrl+S`(페이지 저장),
`Ctrl+Shift+S`(화면 캡처), `Ctrl+O`(파일 열기), `Alt+Home`(새 탭 페이지). 주소창에서 `Ctrl+Enter`는 `www.`과 `.com`을 붙인다.

## 다른 브라우저에서 가져오기

설정 → 가져오기에서 고른다. 이 컴퓨터에 있는 Edge, Chrome, Brave 등의 프로필을 읽기만 하고 바꾸지 않는다.

| | Linux | Mac | Windows |
| --- | --- | --- | --- |
| 즐겨찾기, 방문 기록 | ○ | ○ | ○ |
| 저장한 비밀번호 | ○ | ○ (Mac이 한 번 묻는다) | CSV 파일로 |
| 로그인 상태 | ○ | ○ | × |

- Windows의 Edge와 Chrome은 비밀번호와 로그인 상태를 자기만 풀 수 있게 잠가 둔다. 이 잠금은 우회하지 않는다. 비밀번호는 그 브라우저의 설정에서 CSV로 내보내 가져온다
- 비밀번호는 금고에 넣는다. 금고가 없거나 잠겨 있으면 먼저 만들거나 연다
- 로그인 상태는 쿠키다. 쿠키가 아닌 곳에 적어 두거나 브라우저가 바뀐 것을 알아채는 사이트에서는 다시 로그인해야 한다
- Android 앱은 다른 앱의 자료를 볼 수 없다. PC에서 가져온 뒤 금고를 폰으로 보내거나([PC 연결](#휴대폰-연결)), 비밀번호 → 메뉴에서 CSV 파일을 고른다

## 비밀번호

운영체제의 키링을 쓰지 않는다. 브라우저 안의 금고 파일(`thuthi-vault.json`) 하나에 보관하고, 금고 비밀번호로만 열린다.

- 금고 비밀번호는 어디에도 저장하지 않는다. **잊으면 되찾을 방법이 없다.**
- Argon2id(256MiB, 3회)로 만든 키가 XChaCha20-Poly1305로 전부를 암호화한다. 사이트 주소와 아이디도 읽을 수 없고, 고친 파일은 열리지 않는다
- 시작할 때 잠겨 있고, 쓰지 않으면 15분(설정) 뒤 다시 잠긴다. 보거나 복사하려면 비밀번호를 다시 넣어야 하고, 복사한 것은 30초 뒤 클립보드에서 지운다
- 스스로 채우지 않는다. 사용자가 누르거나 단축키를 쓸 때, 저장한 곳과 정확히 같은 주소의 HTTPS 페이지(또는 이 컴퓨터의 `localhost`)에만 채운다
- 에이전트와 웹 페이지는 금고에 닿을 수 없다. 프로그램이 한 번이라도 조작한 탭에는 비밀번호를 채우지 않는다
- 시크릿 창과 에이전트 탭의 로그인은 저장하지 않는다
- 막지 못하는 것: 이미 이 컴퓨터를 장악한 프로그램(키 입력 가로채기 등)과, 채운 뒤 그 사이트 스스로 하는 일

## parallel-browser

설정 → 에이전트에서 **parallel-browser**를 켜고(기본 꺼짐) **명령 설치**를 누른다. 데몬과 명령, 에이전트용 사용법이
모두 브라우저에 들어 있어 따로 설치할 것은 Node.js뿐이다(녹화에는 `ffmpeg` 4.4 이상도 필요하다).

```bash
parallel-browser nodejs <<'EOF'
const s = await session('일');
await s.goto('https://example.com');
out(await s.title());
EOF
parallel-browser guide        # 에이전트가 읽는 사용법
```

- 명령은 `~/.local/bin/parallel-browser`에 생긴다. Claude Code가 있으면 사용법을 스킬로 넣는다. 같은 이름의 다른 파일은 건드리지 않는다
- 데몬은 브라우저와 함께 켜지고 꺼지며, TCP 포트 없이 이 사용자만 여는 소켓을 쓴다
- parallel-browser 플러그인을 이미 쓰고 있으면 그쪽 명령으로도 이 브라우저를 쓸 수 있다. 다른 브라우저의 확장이 먼저 연결되어 있으면
  양보하고 설정에 그 사실을 표시한다

에이전트가 여는 탭은 내 탭 줄에 섞이지 않고 **에이전트 창**에 모인다. 툴바의 로봇 버튼(`Ctrl+Shift+A`)을 누르면 보고 있던 페이지 위에
작은 브라우저처럼 열린다. 세션마다 색과 이름이 붙고, 탭 전환·주소 입력·뒤로 가기·클릭·입력이 모두 된다.
버튼의 숫자는 일하는 에이전트 수다. 바깥을 누르거나 `Esc`를 누르면 닫히고, 에이전트는 닫혀 있어도 계속 일한다. 포커스와 입력을 가져가지 않는다.

- **내가 하기**를 누르면 에이전트가 멈추고 권한 요청·확인 창·파일 선택이 사용자에게 온다. **돌려주기**를 누르면 이어서 작업한다
- 에이전트가 먼저 넘기면(`handOff`) 툴바 버튼에 이름과 이유가 뜬다. 누르면 그 탭이 열린다
- 맨 오른쪽 버튼은 보고 있는 페이지를 내 탭에서 연다

## 휴대폰 연결

PC와 폰이 같은 [Tailscale](https://tailscale.com) 계정에 있으면 저절로 연결한다. PC가 폰을 찾고, 폰에서 앱을 열면 한 번 묻는다. **연결**을 누르면 끝이다.
PC 설정의 **휴대폰 연결**과 폰의 **PC 연결**에 Tailscale 기기와 상태가 나온다.

- 보던 페이지를 서로 보내고, 상대에 열린 탭을 보고, 즐겨찾기와 로그인 상태를 함께 쓴다. 비밀번호 금고는 PC에서 누를 때만 암호화된 파일 그대로 보낸다
- 로그인 상태: 가 본 사이트의 쿠키를 주고받는다. 이미 로그인한 쪽의 것은 바꾸지 않고, 한쪽에서 로그아웃해도 다른 쪽을 로그아웃시키지 않는다. 폰 앱을 열 때와 닫을 때 오간다. 구글·유튜브는 같은 로그인을 두 기기에서 쓰면 풀릴 수 있어 뺐다. 쿠키가 아닌 곳에 적어 두거나 기기가 바뀐 것을 알아채는 사이트에서는 따로 로그인해야 한다. 양쪽 설정에서 끌 수 있다
- 두 기기끼리만 직접 주고받는다. 우리 서버도 남의 서버도 거치지 않는다. 같은 네트워크가 아니어도 되지만 양쪽 모두 Tailscale이 켜져 있어야 한다
- 폰은 앱이 앞에 있을 때만 이어진다. 그동안 보낸 것은 보낸 기기에 남아 있다가 다시 이어지면 간다
- PC는 연결된 폰이 있을 때만 자기 Tailscale 주소의 47815 포트에서 듣고, 같은 계정의 안드로이드 기기 가운데 연결할 때 건넨 열쇠를 가진 폰만 받는다. 이 포트로 브라우저를 조종할 수는 없다
- 폰은 연결된 PC가 없고 앱이 화면에 있는 동안 자기 Tailscale 주소에서 듣는다. 상대가 내 계정인지 알 수 없어 물어보므로, 모르는 PC면 **안 함**을 누른다
- PC 한 대에 폰 한 대. 시크릿 창과 시크릿 탭의 것은 보내지 않는다

## Android

같은 이름의 앱이 `android/`에 있다. 엔진은 폰에 들어 있는 시스템 WebView(Chromium)이고, 색·간격(`tokens.css`)과 페이지 스크립트는
PC와 같은 파일을 쓴다. Android 10 이상.

```bash
scripts/build-android.sh            # releases/thuthi-browser-release-arm64-v8a.apk (폰), -x86_64.apk (에뮬레이터)
scripts/build-android.sh test       # 단위 시험
```

Docker만 있으면 된다. 처음 한 번 `android/Dockerfile`로 빌드용 이미지를 만든다.
첫 릴리스 빌드가 서명 열쇠 `android/signing.keystore`와 `android/signing.properties`를 만든다. git에 넣지 않으므로 **따로 보관한다.
잃어버리면 설치한 앱을 업데이트할 수 없다.**

- 탭(미리 보기, 그룹, 음소거, 다시 켜면 복원), 시크릿 탭, 즐겨찾기(HTML 가져오기/내보내기), 비밀번호(CSV 가져오기), 기록, 다운로드, 작업 공간, 페이지에서 찾기,
  인쇄·PDF, PC 화면, 사이트 권한, 팝업 차단, 어두운 테마, 주소 표시줄 아래로 옮기기, 번역(폰 안에서, ML Kit)
- 손짓: 페이지 맨 위에서 당기면 새로 고침, 주소 표시줄을 옆으로 쓸면 옆 탭, 페이지 쪽으로 쓸면 탭 목록, 탭 목록에서 옆으로 밀면 닫기(**되돌리기**가 나온다)
- 길게 누르기: 뒤로·앞으로는 갈 수 있는 페이지 목록, 탭 버튼은 새 탭, 메뉴 버튼은 도구 모음 편집.
  링크와 이미지는 그룹으로 묶어 열기, 글자 복사, 내려받기, 이미지 복사·공유, 이미지로 검색(Google 렌즈), 전화번호와 메일 주소는 걸기·보내기·복사
- 검색어 추천: 주소창에 치는 동안 이어질 말을 검색 엔진에서 받는다. **친 글자가 검색 엔진으로 간다.** 주소로 보이는 것과 시크릿 탭에서 친 것은 보내지 않고,
  쿠키도 보내지 않는다. 설정 → **검색어 추천**에서 끈다. 복사해 둔 링크가 있으면 주소창 아래에서 바로 연다
- 시작 페이지의 바로가기: 추가, 이름과 주소 바꾸기, 빼기, 끌어서 순서 바꾸기 (12개까지)
- 비밀번호 금고는 PC와 파일 형식이 같다. 내보낸 파일을 서로 가져올 수 있다. 안드로이드 키 저장소를 쓰지 않는다
- 하단 도구 모음: 버튼을 고르고 순서를 바꾼다(설정 → 하단 도구 모음 편집, 또는 메뉴 버튼을 길게 누르기).
  아래로 읽는 동안 막대가 숨고 위로 올리면 나온다. **주소 표시줄 고정**(기본 꺼짐)과 **하단 도구 모음 고정**(기본 켜짐)은 따로 정한다
- 글자 크기: 메뉴 → **글자 크기**. 웹 페이지(50~200%)와 메뉴·설정·주소 표시줄(80~150%)을 5%씩 따로 정한다.
  글자만이 아니라 그림과 여백도 같은 비율로 바뀐다. 아주 크게 하면 페이지가 화면 밖으로 잘리지 않도록 나머지는 글자만 커진다
- 움직임: 메뉴·패널·탭 바꾸기·탭 닫기. 폰의 "애니메이션 삭제"를 켜면 모두 멈춘다
- 에이전트: 폰을 USB로 연결하고 앱의 설정 → **USB로 연결한 컴퓨터에서 조종**을 켠 다음 컴퓨터에서 실행한다. TCP 포트는 열지 않는다.
  켜 둔 동안 금고는 잠기고 시크릿 탭은 닫힌다. 폰 화면보다 큰 화면 크기는 쓸 수 없다

  ```bash
  node scripts/android-agents.mjs nodejs -e "const s = await session('phone'); await s.goto('https://example.com'); out(await s.title())"
  ```
- WebView라서 없는 것: 확장 프로그램, 웹 푸시 알림. 오래된 WebView는 사이트에 앱 이름(`X-Requested-With`)을 보낸다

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
tests/ui_test.py                       # 전부 (약 1분 30초)
tests/ui_test.py find menu             # 골라서
tests/ui_test.py translation           # 번역. 모델을 내려받으므로 이름을 적을 때만 돈다
tests/ui_test.py --shots /tmp/shots    # 실패한 화면 저장
```

실제 마우스와 키보드 입력으로 브라우저를 조작한다. 시험마다 별도의 Xvfb 화면, 프로필, 소켓을 쓰므로
사용 중인 브라우저에 영향을 주지 않는다. `xvfb xdotool xfwm4 x11-utils dbus`와 글꼴 DejaVu Sans, Noto Sans CJK가 필요하다.

## 폴더

- `host/views/` 브라우저 본체 (Linux/Windows/macOS 공통)
- `ui/chrome/` 크롬 UI, 새 탭·설정·오류 페이지. 빌드할 때 실행 파일에 들어간다
- `ui/page/` 웹 페이지 안에서 도는 스크립트 (로그인 칸 찾기, 번역)
- `third_party/sqlite/` 다른 브라우저의 자료를 읽는다 (SQLite 3.55.0 원본 그대로)
- `third_party/monocypher/` 비밀번호 금고의 암호화 (Monocypher 4.0.3 원본 그대로)
- `agent/` 내장 parallel-browser(브리지, 데몬, 명령, 사용법)
- `android/` Android 앱 (Kotlin, 시스템 WebView), `ui/mobile/` 그 앱의 메뉴와 새 탭 화면
- `scripts/` 제어 CLI, CEF 내려받기, 점검 스크립트
- `tests/` UI 시험
- `host/app/`, `host/poc/` 리눅스 전용 초기 시제품 (QML, 최소 실행)
- `docs/` 초기 실측 기록

## 측정값 (2026-12-25, Linux x64, 로컬 페이지, PSS 합계)

| | 1탭 | 5탭 | 가만히 둘 때 CPU |
| --- | --- | --- | --- |
| 현재 | 374MB | 402MB | 1% 미만 |
| 이전 (c7bb78f) | 366MB | 416MB | 107% |

## 남은 일

- Windows/macOS에서 켜기와 기본 키 말고 나머지 기능 확인. 리눅스의 UI 시험은 X11용이라 거기서 돌지 않는다
- Android: 실제 폰에서 확인(지금까지는 에뮬레이터 API 36). 자동 UI 시험
