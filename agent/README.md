# agent

브라우저가 품고 있는 parallel-browser. 빌드할 때 이 폴더 전체가 실행 파일에 들어가고
(`scripts/embed-assets.py`), 설정에서 켜면 프로필의 `agent/`에 풀어 Node로 실행한다.

- `bridge.mjs`: 브라우저가 실행하는 프로그램. 세션 = 에이전트 창 안의 탭 묶음(제어 API의 그룹)
- `parallel-browser.mjs`: 에이전트가 쓰는 명령
- `runtime/daemon.js`, `client.js`, `relay.js`, `paths.js`: 명령과 브리지를 잇는 부분. 이 사용자만 여는 소켓을 쓴다
- `runtime/ffmpeg.js`: `recorder.js`가 ffmpeg에 주는 인자를 버전에 맞춘다(7은 프레임 시각을 무시하고, 5.1 전에는 `-fps_mode`가 없다).
  플러그인의 `recorder.js`가 스스로 하게 되면 지운다
- `runtime/session.js`, `recorder.js`, `keys.js`, `owner.js`, `hints.js`: thuthi-plugin의 `runtime/`을 복사했다. 코드는 같고, 주석에서 다른 프로젝트 이름과 사용 기록만 뺐다.
  고치지 않는다. 바꿀 것이 있으면 플러그인에서 바꾸고 다시 복사한다. 기준 커밋: `cd87748`
- `skill/`: 에이전트가 읽는 사용법. 플러그인의 것을 이 브라우저에 맞게 고쳤다
