#include "stats.h"
#include "session.h"
#include "session_pool.h"
#include "file_cache.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

ServerStats g_stats;

int64_t now_us()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

void stats_init()
{
    memset(&g_stats, 0, sizeof(g_stats));
    g_stats.start_us = now_us();
}

void stats_record_response(const char* response, bool is_tls)
{
    if (is_tls) g_stats.req_https++;
    else        g_stats.req_http++;

    // "HTTP/1.1 200 OK" -> 200
    if (strncmp(response, "HTTP/1.1 ", 9) != 0) return;
    int code = atoi(response + 9);
    if      (code >= 200 && code < 300) g_stats.status_2xx++;
    else if (code >= 400 && code < 500) g_stats.status_4xx++;
    else if (code >= 500 && code < 600) g_stats.status_5xx++;
}

int stats_to_json(char* buf, size_t len)
{
    // 현재값: 세션 목록을 한 번 훑어서 계산
    int active_http = 0, active_https = 0, handshaking = 0;
    for (ClientSession* s : g_sessions) {
        if (!s->ssl) active_http++;
        else {
            active_https++;
            if (s->state == STATE_HANDSHAKE) handshaking++;
        }
    }

    const ServerStats& st = g_stats;
    double hs_avg_ms = st.hs_ok ? (double)st.hs_time_us_sum / st.hs_ok / 1000.0 : 0.0;

    return snprintf(buf, len,
        "{\n"
        "  \"uptime_sec\": %.1f,\n"
        "  \"connections\": {\n"
        "    \"active_http\": %d,\n"
        "    \"active_https\": %d,\n"
        "    \"handshaking\": %d,\n"
        "    \"total_http\": %llu,\n"
        "    \"total_https\": %llu,\n"
        "    \"rejected_pool_full\": %llu,\n"
        "    \"timeouts\": %llu\n"
        "  },\n"
        "  \"tls\": {\n"
        "    \"handshake_ok\": %llu,\n"
        "    \"handshake_fail\": %llu,\n"
        "    \"handshake_avg_ms\": %.3f,\n"
        "    \"handshake_max_ms\": %.3f,\n"
        "    \"tls1_3\": %llu,\n"
        "    \"tls1_2\": %llu\n"
        "  },\n"
        "  \"requests\": {\n"
        "    \"http\": %llu,\n"
        "    \"https\": %llu,\n"
        "    \"status_2xx\": %llu,\n"
        "    \"status_4xx\": %llu,\n"
        "    \"status_5xx\": %llu\n"
        "  },\n"
        "  \"bytes_sent\": {\n"
        "    \"http\": %llu,\n"
        "    \"https\": %llu\n"
        "  },\n"
        "  \"session_pool\": {\n"
        "    \"in_use\": %zu,\n"
        "    \"available\": %d\n"
        "  },\n"
        "  \"file_cache\": {\n"
        "    \"entries\": %zu\n"
        "  }\n"
        "}\n",
        (now_us() - st.start_us) / 1e6,
        active_http, active_https, handshaking,
        (unsigned long long)st.conn_http, (unsigned long long)st.conn_https,
        (unsigned long long)st.rejected_pool_full, (unsigned long long)st.timeouts,
        (unsigned long long)st.hs_ok, (unsigned long long)st.hs_fail,
        hs_avg_ms, st.hs_time_us_max / 1000.0,
        (unsigned long long)st.tls13, (unsigned long long)st.tls12,
        (unsigned long long)st.req_http, (unsigned long long)st.req_https,
        (unsigned long long)st.status_2xx, (unsigned long long)st.status_4xx,
        (unsigned long long)st.status_5xx,
        (unsigned long long)st.bytes_http, (unsigned long long)st.bytes_https,
        g_sessions.size(), pool_available(),
        cache_count());
}
