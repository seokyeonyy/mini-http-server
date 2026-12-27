#ifndef STATS_H
#define STATS_H

// 서버 전체 통계 (싱글 스레드 이벤트 루프라 락 없이 그냥 더함)
//  - 누적 카운터만 여기 저장
//  - "지금 열려 있는 연결 수" 같은 현재값은 stats_to_json 에서 세션 목록을 보고 계산
//    (늘리고 줄이는 코드를 여기저기 두면 빠뜨리기 쉬워서)

#include <cstddef>
#include <cstdint>

struct ServerStats {
    // 연결
    uint64_t conn_http;          // 받은 HTTP 연결 수 (누적)
    uint64_t conn_https;         // 받은 HTTPS 연결 수 (누적)
    uint64_t rejected_pool_full; // 세션 풀이 바닥나서 거절한 연결
    uint64_t timeouts;           // 타임아웃으로 끊은 연결

    // TLS 핸드셰이크
    uint64_t hs_ok;
    uint64_t hs_fail;            // 프로토콜 오류, 평문 접속, 도중에 끊김 등
    uint64_t hs_time_us_sum;     // 성공한 핸드셰이크 시간 합 (평균 계산용)
    uint64_t hs_time_us_max;
    uint64_t tls13;              // 협상된 버전별 개수
    uint64_t tls12;

    // 요청 / 응답
    uint64_t req_http;
    uint64_t req_https;
    uint64_t status_2xx;
    uint64_t status_4xx;
    uint64_t status_5xx;

    // 전송량 (응답 헤더 + 본문, 암호화 전 평문 기준)
    uint64_t bytes_http;
    uint64_t bytes_https;

    int64_t start_us;            // 서버 시작 시각
};

extern ServerStats g_stats;

// 단조 증가 시계 (마이크로초). 시간 차이 계산용
int64_t now_us();

void stats_init();

// 응답 상태 코드 기록 (write_buf 의 "HTTP/1.1 200 ..." 에서 읽음)
void stats_record_response(const char* response, bool is_tls);

// 현재 통계를 JSON 으로 buf 에 씀. 쓴 길이 반환
int stats_to_json(char* buf, size_t len);

#endif
