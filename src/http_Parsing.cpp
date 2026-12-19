#include "file_cache.h"
#include "http_parser.h"
#include "stats.h"
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <strings.h>
#include <sys/stat.h>

//[1] 상태 코드와 메시지만 주면 간단한 HTML 응답을 만들어 주는 함수
static void build_simple_response(ClientSession* s, int code, const char* msg)
{
    char body[256];
    snprintf(body, sizeof(body), "<html><body><h1>%d%s</h1></body></html>", code, msg);
    s->write_len=snprintf(s->write_buf, sizeof(s->write_buf),
      "HTTP/1.1 %d %s\r\n"
      "Content-Length: %zu\r\n"
      "Content-Type: text/html\r\n"
      "Connection:%s\r\n\r\n%s",
      code, msg, strlen(body),
      s->keep_alive ? "keep-alive":"close", body);

    s->write_pos=0;
    s->state = STATE_WRITING;

}

// GET /stat: 서버 통계를 JSON 으로 응답 (파일 캐시를 거치지 않음)
static void build_stats_response(ClientSession* s)
{
    char body[4096];
    int body_len = stats_to_json(body, sizeof(body));

    s->write_len=snprintf(s->write_buf, sizeof(s->write_buf),
      "HTTP/1.1 200 OK\r\n"
      "Content-Length: %d\r\n"
      "Content-Type: application/json\r\n"
      "Cache-Control: no-store\r\n"          // 매번 최신 값을 받도록
      "Access-Control-Allow-Origin: *\r\n"   // 다른 포트의 대시보드 페이지에서도 fetch 가능
      "Connection: %s\r\n\r\n%s",
      body_len, s->keep_alive ? "keep-alive" : "close", body);

    s->write_pos=0;
    s->state = STATE_WRITING;
}

//버전과 Connection 헤더를 보고 keep-alive 여부 결정하는 함수
static int decide_keep_alive(ClientSession* s, const char* header_end)
{
    int is_11=(strcmp(s->version, "HTTP/1.1")==0);
    
    const char* p=strcasestr(s->read_buf, "\r\nConnection:");
    if(p==NULL || p>header_end)return is_11; // 헤더 없으면 버전 기본값

    char val[32]={0};
    sscanf(p+strlen("\r\nConnection:"), " %31[^\r\n]", val);
    if (strcasecmp(val, "close")==0) return 0;
    if (strcasecmp(val, "keep-alive")==0) return 1;
    return is_11;
}

// 요청 파싱 + 응답 생성 (epoll은 전혀 모름)
void handle_request(ClientSession* s)
{
    //이번 요청의 길이 기록 + keep_alive 기본값
    const char* header_end = strstr(s->read_buf, "\r\n\r\n");
    s->req_len = (header_end - s->read_buf) + 4;
    s->keep_alive = 0;

    //[2]폭 제한 + HTTP 버전까지 파싱, 형식이 틀리면 400
    if(sscanf(s->read_buf, "%15s %255s %15s", s->method, s->path, s->version)!=3)
    {
        build_simple_response(s, 400, "Bad Request");
        return;
    }
    //Get만 지원
    if(strcmp(s->method, "GET")!=0)
    {
        build_simple_response(s, 405, "Method Not Allowed");
        return;
    }
    //keep-alive 판단
    s->keep_alive=decide_keep_alive(s, header_end);
    if(s->req_count>=100) s->keep_alive=0;


    //[3]경로 탐색 차단: '/'로 시작하지 않거나 ".."이 있으면 403
    if(s->path[0]!='/' || strstr(s->path, "..")!=NULL)
    {
        s->keep_alive=0;
        build_simple_response(s, 403, "Forbidden");
        return;
    }
    

    // 통계 엔드포인트
    if(strcmp(s->path, "/stat")==0)
    {
        build_stats_response(s);
        return;
    }

    char file_path[512];
    if (strcmp(s->path, "/") == 0)
    {
        snprintf(file_path, sizeof(file_path), "./www/index.html");
    } else {
        snprintf(file_path, sizeof(file_path), "./www%s", s->path);
    }

    // 캐시에서 파일 정보 가져오기 (없으면 cache_get이 open + fstat 후 저장)
    CacheEntry* e=cache_get(file_path);
    if(e==NULL)
    {
        build_simple_response(s, 404, "Not Found");
        return;
    }
    // 헤더만 write_buf에 만듦 (본문은 sendfile로 따로 보냄)
    s->write_len=snprintf(s->write_buf, sizeof(s->write_buf),
                            "HTTP/1.1 200 OK\r\n"
                            "Content-Length: %ld\r\n"
                            "Content-Type: text/html\r\n"
                            "Connection: %s\r\n\r\n",
                            (long)e->size,
                            s->keep_alive ? "keep-alive" : "close");


    // 공유 fd를 빌려서 sendfile에 사용 (offset은 세션마다 따로)
    s->file_entry=e;
    s->file_fd=e->fd;
    s->file_off=0;
    s->file_remain=e->size;
    
    
    s->write_pos=0;
    s->state=STATE_WRITING;
   

}