CXX = g++
CXXFLAGS = -Wall -Wextra -std=c++17 -Iinclude -pthread
LDLIBS = -lssl -lcrypto

# 서버 소스 파일 목록 (파일이 늘어나면 여기에만 추가)
SRCS = src/main.cpp \
       src/epoll.cpp \
       src/http_Parsing.cpp \
       src/session.cpp \
       src/session_pool.cpp \
       src/file_cache.cpp \
       src/tls_context.cpp \
       src/tls_io.cpp \
       src/stats.cpp

HEADERS = $(wildcard include/*.h)

all: server test_runner

# 소스나 헤더 중 하나라도 바뀌면 다시 빌드 (기본: 디버그용)
server: $(SRCS) $(HEADERS)
	$(CXX) $(CXXFLAGS) -g -o server $(SRCS) $(LDLIBS)

# 성능 측정용 빌드 (최적화 켬)
bench: $(SRCS) $(HEADERS)
	$(CXX) $(CXXFLAGS) -O2 -o server $(SRCS) $(LDLIBS)

# 메모리 오류 검사용 빌드 (ASan)
asan: $(SRCS) $(HEADERS)
	$(CXX) $(CXXFLAGS) -g -fsanitize=address -o server $(SRCS) $(LDLIBS)

test_runner: test/load_test.cpp
	$(CXX) $(CXXFLAGS) -o test_runner test/load_test.cpp

# TLS 컨텍스트 단독 테스트
tls_test: src/tls_context.cpp src/tls_test.cpp include/tls.h
	$(CXX) $(CXXFLAGS) -o tls_test src/tls_context.cpp src/tls_test.cpp $(LDLIBS)

clean:
	rm -f server test_runner tls_test

.PHONY: all clean bench asan