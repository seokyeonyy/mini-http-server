# mini-http-server

Linux epoll 기반 **HTTP/1.1 웹 서버**에 **OpenSSL non-blocking TLS(HTTPS)** 를 붙이고,
그 비용을 직접 측정·분석한 C++ 개인 프로젝트입니다. 서버를 직접 구현한 만큼, 성능뿐 아니라 TLS 설정과 기본적인 웹 취약점(경로 순회 등) 측면에서 안전하게 동작하는지도 직접 점검하는 것을 목표로 한다.

- 싱글 스레드 edge-triggered epoll 이벤트 루프
- HTTP(8080)와 HTTPS(8443)를 한 이벤트 루프에서 동시에 처리 (TLS 1.3 / 1.2)
- 세션 메모리풀, `sendfile` zero-copy 전송, 파일 캐시
- 서버 통계 `/stat` API와 실시간 대시보드
- HTTP vs HTTPS 벤치마크와 성능 버그 분석
- 직접 구현한 서버의 TLS 설정·웹 취약점 보안 진단 (nmap, 경로 순회)

> kTLS(커널 TLS)는 사용하지 않습니다. 사용자 공간에서 OpenSSL 을 non-blocking 으로 연동하는 것까지가 이번 범위이며,
> 그 비용을 측정해 kTLS 도입 효과를 비교할 기준점을 만드는 것이 목표입니다.

---

## 주요 기능

| 영역 | 내용 |
|---|---|
| 이벤트 루프 | `epoll` edge-triggered, non-blocking 소켓, keep-alive(연결당 최대 100요청), 10초 유휴 타임아웃 |
| 메모리 | 세션 1024개를 시작 시 정적 할당하는 메모리풀 (ASan poisoning 으로 해제 후 사용 검출) |
| 파일 전송 | HTTP: `sendfile` zero-copy + `MSG_MORE` / HTTPS: `pread` + `SSL_write` |
| 파일 캐시 | 열어 둔 fd 재사용, 5초마다 `stat` 으로 변경 감지 (inode, 크기, 수정 시각) |
| TLS | OpenSSL 3, non-blocking 핸드셰이크 상태 머신, ECDSA P-256 인증서 |
| 관측 | `/stat` JSON (연결, 핸드셰이크, 요청, 전송량, 풀, 캐시), 실시간 대시보드 |

## 구조
![mini-http-server 구조](docs/architecture.png)

```
                         +----------------- epoll (edge-triggered) ------------------+
 :8080 (HTTP)  --accept--+                                                            |
 :8443 (HTTPS) --accept--+--> ClientSession (메모리풀)                                |
                         |      state: HANDSHAKE -> READING_HEADER -> WRITING -> ...  |
                         |                                                            |
                         |   I/O 계층  conn_read / conn_write / conn_handshake        |
                         |     ssl == NULL  -> read / send / sendfile                 |
                         |     ssl != NULL  -> SSL_read_ex / SSL_write_ex             |
                         |                                                            |
                         |   HTTP 파서 / 응답 생성 / 파일 캐시  (TLS 를 모름)          |
                         +------------------------------------------------------------+
```

- **I/O 추상화 계층**(`tls_io.cpp`): 이벤트 루프는 `read`/`write` 대신 `conn_read`/`conn_write` 만 부릅니다.
  결과는 `IO_OK / IO_WANT_READ / IO_WANT_WRITE / IO_CLOSED / IO_ERROR` 로 통일되어,
  HTTP 파서·메모리풀·파일 캐시는 TLS 를 전혀 모릅니다.
- **상태 기반 분기**: TLS 는 읽다가 쓰기를, 쓰다가 읽기를 요구할 수 있어서
  (`SSL_ERROR_WANT_WRITE` 등) 이벤트 종류가 아니라 세션 상태로 핸들러를 고릅니다.

## 빌드와 실행

### 필요한 것

```bash
sudo apt install g++ make libssl-dev     # OpenSSL 3.x
sudo apt install wrk                     # 벤치마크용 (선택)
```

### 인증서 만들기

`cert.pem`, `key.pem` 을 프로젝트 루트에 둡니다 (`.gitignore` 에 포함, 저장소에 올리지 않음).
없으면 서버는 HTTPS 없이 HTTP 만 실행합니다.

**방법 A: mkcert (권장, 브라우저 경고 없음)**
```bash
sudo apt install mkcert libnss3-tools
mkcert -install
mkcert -ecdsa -cert-file cert.pem -key-file key.pem localhost 127.0.0.1 ::1
```

**방법 B: 자체 서명 (브라우저 경고가 뜸, curl 은 `-k` 필요)**
```bash
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout key.pem -out cert.pem -days 365 -subj "/CN=localhost" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
```

### 빌드

```bash
make            # 디버그 빌드 (-g)
make bench      # 성능 측정용 (-O2)
make asan       # 메모리 오류 검사 (AddressSanitizer)
make tls_test   # TLS 컨텍스트 단독 테스트
```

### 실행

```bash
./server        # 프로젝트 루트(www/ 가 있는 곳)에서 실행
```

| 주소 | 내용 |
|---|---|
| `http://localhost:8080/` | `www/index.html` |
| `https://localhost:8443/` | 같은 페이지, HTTPS |
| `http://localhost:8080/stat` | 서버 통계 JSON ([명세](docs/stat_api.md)) |
| `https://localhost:8443/my_dashboard.html` | 실시간 대시보드 |

```bash
curl https://localhost:8443/                      # mkcert 인증서일 때
curl -kv https://localhost:8443/ 2>&1 | grep "SSL connection"
```

## 실시간 대시보드

`/stat` 을 1초마다 받아 **누적값의 차이 / 경과 시간** 으로 초당 값을 계산합니다.
서버는 누적 카운터만 내보내고, 계산은 브라우저가 합니다.

- 초당 HTTP/HTTPS 요청, 초당 TLS 핸드셰이크, 요청 대비 핸드셰이크 비율
- 현재 HTTPS 연결, 핸드셰이크 실패, 세션 풀 사용량, 파일 캐시 항목
- 최근 60초 그래프 (Chart.js), 서버 연결 상태 표시

```bash
wrk -t2 -c100 -d20s https://127.0.0.1:8443/                         # keep-alive: 핸드셰이크 ~1%
wrk -t2 -c50  -d20s -H "Connection: close" https://127.0.0.1:8443/  # 매 요청 새 연결: ~100%
```

## 벤치마크

**환경**: VMware Ubuntu, 2코어. 서버와 wrk 를 같은 VM 에서 실행. `make bench`(-O2), wrk `-t2`, 3라운드 × 10초 평균.
스크립트: `scripts/bench_tls.sh` (HTTP/HTTPS 를 라운드마다 순서를 바꿔 번갈아 측정).

### HTTP vs HTTPS (ECDSA P-256, `bench_results/tls_1219_1725.md`)

| 시나리오 | 내용 | 연결 | HTTP req/s | HTTPS req/s | HTTPS/HTTP |
|---|---|---|---|---|---|
| `small_ka` | index.html, keep-alive | 100 | 99,260 | 46,289 | **46.6%** |
| `small_ka_hi` | 같음, 연결 500 | 500 | 80,715 | 35,810 | 44.4% |
| `big_ka` | 1MB 파일, keep-alive | 50 | 4,244 | 756 | **17.8%** |
| `small_new` | 요청마다 새 연결 | 50 | 21,338 | 1,574 | **7.4%** |

HTTPS 비용을 세 가지로 나눠 볼 수 있습니다.

- **암호화 비용** (`small_ka`, 약 47%): 연결을 재사용하므로 AES-GCM 암호화와 레코드 처리 비용만 남습니다.
- **zero-copy 손실** (`big_ka`, 약 18%): HTTP 는 `sendfile` 로 커널 안에서 보내지만,
  HTTPS 는 파일을 사용자 공간으로 읽어 암호화한 뒤 다시 커널로 보내야 합니다. **kTLS 가 줄일 수 있는 부분**입니다.
- **핸드셰이크 비용** (`small_new`, 약 7%): 매 요청 핸드셰이크. 같은 HTTPS 라도 keep-alive 와 약 29배 차이로,
  연결 재사용이 왜 중요한지 보여 줍니다.

### RSA-2048 vs ECDSA P-256 (`bench_results/rsa_vs_ecdsa.md`)

| 인증서 | 서버 CPU | 핸드셰이크당 서버 CPU 시간 |
|---|---|---|
| RSA-2048 | 81.8% | 0.35ms |
| ECDSA P-256 | 41.7% | **0.18ms (약 48% 감소)** |

ECDSA 는 서명이 가벼워 서버 핸드셰이크 비용이 약 절반입니다.
다만 같은 2코어 VM 의 wrk(검증 비용은 ECDSA 가 더 큼)가 병목이 되어 처리량 숫자는 비슷하게 나왔습니다.
**부하 생성기와 서버를 같은 머신에서 돌리면 서버 개선이 처리량에 드러나지 않을 수 있다**는 측정 방법론의 교훈입니다.

### 기존 기능: 파일 캐시 (`bench_results/compare_1116_1331.txt`)

| | req/s (5회 평균) | 시스템 콜 수 (`strace -c`) |
|---|---|---|
| 캐시 적용 전 | 41,908 | 81,129 |
| 캐시 적용 후 | **56,714 (+35%)** | **51,125 (-37%)** |

## 문제 해결 기록

### 1. ET 모드에서 OpenSSL 내부 버퍼에 남은 요청 (커밋 `3b823bf`)

TLS 레코드 하나가 `read_buf` 남은 공간보다 크면, 다음 요청 일부가 **이미 복호화된 채 OpenSSL 내부 버퍼**에 남습니다.
소켓은 비어 있으므로 edge-triggered epoll 이 다시 깨우지 않아 연결이 멈춥니다.
응답 전송 후 TLS 세션이면 바로 다시 읽도록 고쳤습니다.

- 재현: `python3 scripts/tls_pending_test.py` → 수정 전 `1 / 2`, 수정 후 `2 / 2`

### 2. HTTPS keep-alive 요청마다 40ms 지연 (커밋 `2683538`)

첫 벤치마크에서 keep-alive HTTPS 가 HTTP 의 2% 수준이었습니다.
처리량을 연결 수로 나눠 보니 요청 하나에 약 40ms 가 일정하게 걸렸고, 연결 하나로 측정하자 요청당 44ms 였습니다.

- 원인: 헤더와 본문을 따로 `SSL_write` 해서 TCP 세그먼트가 둘로 나뉨 →
  **Nagle 알고리즘**이 두 번째를 붙잡고, 클라이언트는 **delayed ACK** 로 최대 40ms 늦게 응답.
  평문은 `MSG_MORE` + `sendfile` 로 묶어 보내서 문제가 없었습니다.
- 수정: 헤더 뒤 빈 공간에 본문 앞부분을 붙여 **TLS 레코드 하나로** 전송, HTTPS 소켓에 `TCP_NODELAY`.
- 결과: 요청당 44ms → 0.05ms, `small_ka` HTTPS 처리량 HTTP 대비 **2.4% → 47.3%**
  (`bench_results/tls_1219_1629.md` → `tls_1219_1658.md`, RSA 인증서 기준)
- 확인: `python3 scripts/keepalive_latency.py https`


## 보안 진단

구현한 HTTPS 서버를 보안 관점에서 점검했다.

### 1. TLS 설정 (nmap ssl-enum-ciphers)

    nmap --script ssl-enum-ciphers -p 8443 127.0.0.1

| 항목 | 결과 |
|---|---|
| 프로토콜 | TLS 1.3 |
| 암호 스위트 | AES-256-GCM / ChaCha20-Poly1305 / AES-128-GCM (모두 A) |
| 키 교환 | X25519 (전방향 비밀성) |
| cipher preference | server (서버가 우선순위 통제) |
| least strength | **A** |

![TLS 설정 스캔 결과](docs/security/nmap_tls.png)
구버전 프로토콜(SSLv3, TLS 1.0/1.1)과 취약 암호(RC4, 3DES)가
노출되지 않음을 확인했다.


### 2. 경로 순회(Path Traversal)

    curl -k --path-as-is "https://localhost:8443/../../etc/passwd"
    curl -k "https://localhost:8443/..%2f..%2fetc%2fpasswd"

| 페이로드 | 결과 |
|---|---|
| 원시 경로 (`../`, --path-as-is) | **403 Forbidden** |
| URL 인코딩 (`..%2f`) | **403 Forbidden** |

![경로 순회 403 차단](docs/security/path_traversal.png)
curl이 클라이언트에서 `../` 를 정규화하므로, 원시 페이로드 검증에는
`--path-as-is` 로 정규화를 막고 서버에 그대로 전달해야 함을 확인했다.
두 방식 모두 문서 루트(`www/`) 밖 접근이 차단됨을 확인했다.

### 식별된 보안 한계

- `/stat` 이 인증 없이 서버 내부 상태를 노출 (로컬 데모용) → 내부망 전용 또는 인증 필요
- HTTP 파서가 직접 구현이므로 추가 퍼징(ASan 연계)으로 메모리 안전성 검증 예정

## 디렉터리

```
include/, src/
  main.cpp            리스너 생성(8080, 8443), TLS 컨텍스트, 시작
  epoll.cpp           이벤트 루프, accept, 핸드셰이크/읽기/쓰기 핸들러
  tls_context.cpp     SSL_CTX 초기화 (RAII)
  tls_io.cpp          I/O 추상화 계층 (평문 / TLS)
  http_Parsing.cpp    요청 파싱, 응답 생성, /stat
  session.cpp         세션 생성/정리/keep-alive 리셋
  session_pool.cpp    세션 메모리풀
  file_cache.cpp      파일 캐시
  stats.cpp           통계 카운터, JSON 출력
www/                  문서 루트 (index.html, 대시보드)
scripts/              벤치마크, 버그 재현/측정 스크립트
bench_results/        측정 결과 (md 요약, csv 원본, 서버 통계 json)
docs/stat_api.md      /stat API 명세
test/load_test.cpp    부하 테스트 클라이언트
```

## 한계와 다음 계획

| 한계 | 근거 | 다음 계획 |
|---|---|---|
| HTTPS 에서 zero-copy 불가 | `big_ka` HTTP 대비 18% | **kTLS** (`SSL_OP_ENABLE_KTLS` + `SSL_sendfile`) |
| 싱글 스레드 | 연결 500개에서 HTTPS p99 71~351ms | 코어별 이벤트 루프 + `SO_REUSEPORT` |
| 핸드셰이크 비용 | `small_new` HTTP 대비 7% | TLS 세션 재개 측정, keep-alive 한도 100 → 1000 |
| 측정 환경 | 같은 VM 의 wrk 가 병목 | 부하 생성기를 별도 머신에서 실행 |
| HTTP 기능 | `GET` 만 지원, `Content-Type` 이 항상 `text/html` | 확장자별 MIME 타입, 메서드 확장 |
| `/stat` 보안 | 인증 없이 내부 상태 공개 (로컬 데모용) | 내부망 전용 또는 인증 |