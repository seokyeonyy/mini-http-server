# `/stat` API 명세

서버 내부 통계를 JSON 으로 돌려주는 엔드포인트.
JSON 은 `src/stats.cpp` 의 `stats_to_json()` 이 만들고, 값은 `src/epoll.cpp` 의 이벤트 루프에서 기록한다.

## 요청

| 항목 | 값 |
|---|---|
| 메서드 | `GET` (다른 메서드는 405) |
| 경로 | `/stat` |
| 포트 | `8080` (HTTP), `8443` (HTTPS) - 어느 쪽이든 같은 값 |
| 예시 | `curl http://localhost:8080/stat` |

## 응답 헤더

| 헤더 | 값 | 이유 |
|---|---|---|
| `Content-Type` | `application/json` | |
| `Cache-Control` | `no-store` | 브라우저가 캐시하지 않고 매번 최신 값을 받도록 |
| `Access-Control-Allow-Origin` | `*` | 다른 주소에서 띄운 대시보드에서도 `fetch` 가능 |
| `Connection` | `keep-alive` / `close` | 요청에 따라 |

## 값의 두 종류

이 문서의 표에서 **종류** 칸은 아래 둘 중 하나다.

- **누적**: 서버가 시작된 뒤로 계속 커지기만 하는 값. 초당 값이 필요하면
  `(이번 값 - 직전 값) / (이번 uptime_sec - 직전 uptime_sec)` 로 직접 계산한다.
- **현재**: 지금 이 순간의 상태. 그대로 표시하면 된다.
  서버가 따로 세지 않고 `/stat` 요청을 받을 때 세션 목록을 훑어서 계산한다 (증감 누락 방지).

서버를 재시작하면 모든 값이 0 부터 다시 시작한다 (메모리에만 저장).
재시작 여부는 `uptime_sec` 이 이전보다 작아졌는지로 알 수 있다.

## 필드

### 최상위

| 경로 | 타입 | 종류 | 의미 |
|---|---|---|---|
| `uptime_sec` | 실수 | 누적 | 서버 시작 후 경과 시간(초). 단조 증가 시계(`CLOCK_MONOTONIC`) 기준이라 시스템 시간을 바꿔도 영향 없음 |

### `connections` - 연결

| 경로 | 타입 | 종류 | 의미 | 기록 위치 |
|---|---|---|---|---|
| `connections.active_http` | 정수 | 현재 | 열려 있는 HTTP 연결 수. `/stat` 을 요청한 연결 자신도 포함 | 세션 목록에서 `ssl == NULL` 인 것 |
| `connections.active_https` | 정수 | 현재 | 열려 있는 HTTPS 연결 수 (핸드셰이크 중 포함) | 세션 목록에서 `ssl != NULL` 인 것 |
| `connections.handshaking` | 정수 | 현재 | 그중 아직 TLS 핸드셰이크 중인 연결 수 | `state == STATE_HANDSHAKE` |
| `connections.total_http` | 정수 | 누적 | 받은 HTTP 연결 수 | `accept_all()` |
| `connections.total_https` | 정수 | 누적 | 받은 HTTPS 연결 수 | `accept_all()` (SSL 객체 생성 성공 후) |
| `connections.rejected_pool_full` | 정수 | 누적 | 세션 풀(1024개)이 바닥나서 바로 닫은 연결 수 | `accept_all()` |
| `connections.timeouts` | 정수 | 누적 | 10초 동안 활동이 없어 서버가 끊은 연결 수 | 이벤트 루프 타임아웃 검사 |

### `tls` - TLS 핸드셰이크

| 경로 | 타입 | 종류 | 의미 | 기록 위치 |
|---|---|---|---|---|
| `tls.handshake_ok` | 정수 | 누적 | 성공한 핸드셰이크 수 | `handle_handshake()` |
| `tls.handshake_fail` | 정수 | 누적 | 실패한 핸드셰이크 수 (아래 참고) | 3곳, 아래 참고 |
| `tls.handshake_avg_ms` | 실수 | 누적 평균 | 성공한 핸드셰이크의 평균 시간(ms). 성공이 0번이면 `0` | `handle_handshake()` |
| `tls.handshake_max_ms` | 실수 | 누적 최댓값 | 가장 오래 걸린 핸드셰이크 시간(ms) | `handle_handshake()` |
| `tls.tls1_3` | 정수 | 누적 | TLS 1.3 으로 협상된 연결 수 | `handle_handshake()` |
| `tls.tls1_2` | 정수 | 누적 | TLS 1.2 로 협상된 연결 수 (서버는 1.2 미만을 거부) | `handle_handshake()` |

**핸드셰이크 시간**은 `accept` 부터 핸드셰이크 완료까지의 실제 경과 시간이다.
네트워크 왕복과, 부하가 몰릴 때 싱글 스레드 이벤트 루프에서 차례를 기다린 시간이 포함된다.
CPU 가 실제로 쓴 시간보다 길게 나올 수 있다 (예: ECDSA 서명은 약 0.2ms 인데 부하 중 평균은 20ms 이상).

**`handshake_fail` 이 올라가는 경우**

1. OpenSSL 이 에러를 돌려줌: 프로토콜 오류, HTTPS 포트에 평문 HTTP 로 접속, 브라우저가 인증서를 거부 등
2. 핸드셰이크 도중 상대가 연결을 끊음 (`EPOLLRDHUP` 등). 부하 테스트 도구가 끝나는 순간 진행 중이던 연결도 여기에 포함
3. 핸드셰이크 도중 10초 타임아웃 (이때는 `connections.timeouts` 도 같이 올라감)

### `requests` - 요청과 응답

| 경로 | 타입 | 종류 | 의미 |
|---|---|---|---|
| `requests.http` | 정수 | 누적 | 처리한 HTTP 요청 수 |
| `requests.https` | 정수 | 누적 | 처리한 HTTPS 요청 수 |
| `requests.status_2xx` | 정수 | 누적 | 200번대 응답 수 |
| `requests.status_4xx` | 정수 | 누적 | 400번대 응답 수 (400, 403, 404, 405) |
| `requests.status_5xx` | 정수 | 누적 | 500번대 응답 수 (현재 서버는 만들지 않음) |

- 응답을 만든 직후(`try_process()` 에서 `handle_request()` 다음)에 센다.
  그래서 지금 이 `/stat` 요청 자체는 이번 응답에 포함되지 않고 다음 응답부터 반영된다.
- 상태 코드는 응답 첫 줄(`HTTP/1.1 200 OK`)에서 읽는다. 3xx 는 서버가 만들지 않아 따로 세지 않는다.
- `http + https` 와 `2xx + 4xx + 5xx` 는 같다.

### `bytes_sent` - 전송량

| 경로 | 타입 | 종류 | 의미 | 기록 위치 |
|---|---|---|---|---|
| `bytes_sent.http` | 정수 (바이트) | 누적 | HTTP 로 보낸 응답 헤더 + 본문 | `send()` + `sendfile()` |
| `bytes_sent.https` | 정수 (바이트) | 누적 | HTTPS 로 보낸 응답 헤더 + 본문 | `SSL_write()` |

HTTPS 는 **암호화 전 평문 기준**이다. 실제로 네트워크에 나간 바이트는
TLS 레코드 헤더와 인증 태그만큼 조금 더 많다.

### `session_pool` - 세션 메모리풀

| 경로 | 타입 | 종류 | 의미 |
|---|---|---|---|
| `session_pool.in_use` | 정수 | 현재 | 사용 중인 세션 수 (= 열린 연결 수) |
| `session_pool.available` | 정수 | 현재 | 남은 세션 수 |

`in_use + available` = 풀 크기 (1024, `src/session_pool.cpp` 의 `POOL_SIZE`).
`available` 이 0 이 되면 새 연결은 `connections.rejected_pool_full` 로 집계되고 바로 닫힌다.

### `file_cache` - 파일 캐시

| 경로 | 타입 | 종류 | 의미 |
|---|---|---|---|
| `file_cache.entries` | 정수 | 현재 | 캐시에 들어 있는 파일 수 (`cache_count()`). 404 난 경로는 캐시하지 않음 |

## 응답 예시

서버 시작 직후 HTTP 3번, HTTPS 3번, HTTPS 404 1번, HTTPS 포트에 평문 접속 1번을 보낸 뒤 `/stat` 요청:

```json
{
  "uptime_sec": 1.0,
  "connections": {
    "active_http": 1,
    "active_https": 0,
    "handshaking": 0,
    "total_http": 4,
    "total_https": 5,
    "rejected_pool_full": 0,
    "timeouts": 0
  },
  "tls": {
    "handshake_ok": 4,
    "handshake_fail": 1,
    "handshake_avg_ms": 2.137,
    "handshake_max_ms": 2.854,
    "tls1_3": 4,
    "tls1_2": 0
  },
  "requests": {
    "http": 3,
    "https": 4,
    "status_2xx": 6,
    "status_4xx": 1,
    "status_5xx": 0
  },
  "bytes_sent": {
    "http": 339,
    "https": 480
  },
  "session_pool": {
    "in_use": 1,
    "available": 1023
  },
  "file_cache": {
    "entries": 1
  }
}
```

읽는 법:
- `total_http` 4 = 일반 요청 3 + 지금 `/stat` 을 요청한 연결 1. 그 연결이 `active_http` 1 이다.
- `requests.http` 3 = `/stat` 요청은 아직 포함되지 않음.
- `total_https` 5 = 핸드셰이크 성공 4 (`200` 3 + `404` 1) + 실패 1 (평문 접속).
- `file_cache.entries` 1 = `index.html` 하나. `/nope` 은 404 라 캐시되지 않음.

## JavaScript 사용 예

```js
let prev = null;

async function poll() {
  const s = await (await fetch("/stat", { cache: "no-store" })).json();

  // 현재값: 그대로 사용
  const pool = s.session_pool.in_use;

  // 누적값: 직전 응답과의 차이로 초당 값 계산
  if (prev && s.uptime_sec > prev.uptime_sec) {
    const dt = s.uptime_sec - prev.uptime_sec;
    const httpsRps = (s.requests.https - prev.requests.https) / dt;
    const handshakesPerSec = (s.tls.handshake_ok - prev.tls.handshake_ok) / dt;
  }
  prev = s;   // uptime_sec 이 줄었다면 서버가 재시작된 것
}

setInterval(poll, 1000);
```

## 주의

- 서버 내부 상태를 인증 없이 보여준다. 로컬 데모용이며, 실제 서비스라면 접근을 막아야 한다.
- 싱글 스레드 이벤트 루프에서 기록하므로 락 없이 더한다. 멀티 스레드로 바꾸면 원자적 연산이나 스레드별 카운터가 필요하다.
- 필드를 추가하려면 `include/stats.h` 의 `ServerStats` 에 카운터 추가 → 이벤트 루프에서 기록 → `stats_to_json()` 문자열에 추가.
