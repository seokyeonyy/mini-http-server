#!/usr/bin/env python3
# keep-alive 연결 하나로 요청을 순서대로 보내고 요청당 평균 시간 측정
#
# Nagle + delayed ACK 지연 확인용:
#   - 수정 전 HTTPS: 요청당 ~40ms (헤더/본문이 TLS 레코드 2개로 나뉘어 Nagle 에 걸림)
#   - 수정 후 HTTPS: HTTP 와 비슷한 수준
#
# 사용법: 서버 실행 후
#   python3 scripts/keepalive_latency.py http
#   python3 scripts/keepalive_latency.py https
# 요청 수는 서버의 keep-alive 한도(100)보다 작게 기본 90
import socket
import ssl
import sys
import time

proto = sys.argv[1] if len(sys.argv) > 1 else "https"
n = int(sys.argv[2]) if len(sys.argv) > 2 else 90

raw = socket.create_connection(("127.0.0.1", 8443 if proto == "https" else 8080))
if proto == "https":
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE  # 자체 서명 인증서라 검증 생략 (테스트 전용)
    s = ctx.wrap_socket(raw)
else:
    s = raw
s.settimeout(5)

req = b"GET / HTTP/1.1\r\nHost: x\r\n\r\n"
t0 = time.perf_counter()
for i in range(n):
    s.sendall(req)
    buf = b""
    while b"\r\n\r\n" not in buf:
        d = s.recv(65536)
        if not d:
            sys.exit(f"서버가 {i}번째 요청에서 연결을 닫음")
        buf += d
    head, body = buf.split(b"\r\n\r\n", 1)
    clen = next(int(l.split(b":")[1]) for l in head.split(b"\r\n")
                if l.lower().startswith(b"content-length"))
    while len(body) < clen:
        body += s.recv(65536)

print(f"{proto}: {(time.perf_counter() - t0) / n * 1000:.2f} ms/request ({n} requests, 1 connection)")
