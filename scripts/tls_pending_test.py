#!/usr/bin/env python3
# ET 모드 + OpenSSL 내부 버퍼 버그 재현 스크립트
#
# 요청 2개를 TLS 레코드 하나(~9KB)에 담아 보낸다.
# 서버의 read_buf 남은 공간(8191)보다 레코드가 커서, 두 번째 요청의 뒷부분이
# 이미 복호화된 채로 OpenSSL 내부 버퍼(SSL_pending)에 남는다.
# 소켓은 비어 있으므로 edge-triggered epoll 은 다시 깨워주지 않는다.
#   - 수정 전: 첫 응답만 오고 멈춤  -> "1 / 2"
#   - 수정 후: 두 응답 모두 도착     -> "2 / 2"
#
# 사용법: 서버 실행 후  python3 scripts/tls_pending_test.py
import socket
import ssl

ctx = ssl.create_default_context()
ctx.check_hostname = False
ctx.verify_mode = ssl.CERT_NONE  # 자체 서명 인증서라 검증 생략 (테스트 전용)

s = ctx.wrap_socket(socket.create_connection(("127.0.0.1", 8443)))

def pad(n):
    return b"X-Pad: " + b"a" * n + b"\r\n"

r1 = b"GET / HTTP/1.1\r\nHost: x\r\n" + pad(3000) + b"\r\n"
r2 = b"GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n" + pad(6000) + b"\r\n"
s.sendall(r1 + r2)

s.settimeout(3)
data = b""
try:
    while True:
        d = s.recv(65536)
        if not d:
            break
        data += d
except socket.timeout:
    pass

print(f"{data.count(b'200 OK')} / 2 responses")
