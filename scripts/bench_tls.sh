#!/bin/bash
# HTTP vs HTTPS 벤치마크 (wrk)
#
# 사용법: ./scripts/bench_tls.sh [반복 횟수] [측정 시간]
# 예시:   ./scripts/bench_tls.sh 3 10s
# 반드시 프로젝트 루트(www 폴더, cert.pem/key.pem 이 있는 곳)에서 실행할 것
#
# 시나리오
#   small_ka   : index.html, keep-alive (연결 재사용 -> 암호화 비용만 측정)
#   small_ka_hi: 위와 같고 동시 연결 수만 늘림 (많은 연결을 버티는지)
#   big_ka     : 1MB 파일, keep-alive (HTTP=sendfile vs HTTPS=pread+SSL_write)
#   small_new  : index.html, 요청마다 새 연결 (HTTPS 는 매번 핸드셰이크)
#
# 결과: bench_results/tls_<날짜>.csv (모든 측정값), tls_<날짜>.md (평균 요약표)

ROUNDS=${1:-3}
DURATION=${2:-10s}
THREADS=2
HTTP=http://127.0.0.1:8080
HTTPS=https://127.0.0.1:8443

# 시나리오: 이름 | 경로 | 동시 연결 수 | 추가 헤더
SCENARIOS=(
    "small_ka|/|100|"
    "small_ka_hi|/|500|"
    "big_ka|/bench_1m.bin|50|"
    "small_new|/|50|Connection: close"
)

# ---------- 사전 점검 ----------
command -v wrk >/dev/null || { echo "wrk 가 없습니다: sudo apt install wrk"; exit 1; }
[ -d www ] || { echo "프로젝트 루트에서 실행하세요 (www 폴더 없음)"; exit 1; }
[ -f cert.pem ] && [ -f key.pem ] || { echo "cert.pem/key.pem 이 없습니다"; exit 1; }
if pgrep -x server >/dev/null; then
    echo "server 가 이미 실행 중입니다. 먼저 종료하세요 (pkill -x server)."
    exit 1
fi

# 연결을 많이 열기 때문에 fd 제한을 올려둠 (기본 1024 면 500 연결에서 부족할 수 있음)
ulimit -n 65535 2>/dev/null || ulimit -n "$(ulimit -Hn)" 2>/dev/null

# 최적화 빌드 (ASan 빌드는 느려서 숫자가 왜곡됨)
echo "[build] make bench"
make bench >/dev/null || { echo "빌드 실패"; exit 1; }

# 큰 파일 준비 (www/*.bin 은 .gitignore 에 있음)
[ -f www/bench_1m.bin ] || head -c 1048576 /dev/urandom > www/bench_1m.bin

mkdir -p bench_results
STAMP=$(date +%m%d_%H%M)
CSV="bench_results/tls_${STAMP}.csv"
MD="bench_results/tls_${STAMP}.md"
echo "scenario,proto,conns,round,rps,lat_avg_ms,lat_p99_ms,transfer_per_sec,errors" > "$CSV"

# ---------- 서버 실행 ----------
./server >/dev/null 2>&1 &
SERVER_PID=$!
trap 'kill $SERVER_PID 2>/dev/null; wait $SERVER_PID 2>/dev/null' EXIT
sleep 1
curl -sk -o /dev/null "$HTTPS/" || { echo "서버 HTTPS 응답 없음"; exit 1; }

# wrk 의 지연 시간 표기(850.12us, 1.23ms, 2.01s)를 ms 로 변환
to_ms() {
    awk -v v="$1" 'BEGIN {
        if (v ~ /us$/)      { sub(/us$/, "", v); printf "%.3f", v / 1000 }
        else if (v ~ /ms$/) { sub(/ms$/, "", v); printf "%.3f", v }
        else if (v ~ /s$/)  { sub(/s$/,  "", v); printf "%.3f", v * 1000 }
        else                { printf "%s", v }
    }'
}

run_one() {  # $1=scenario $2=proto $3=url $4=conns $5=header $6=round
    local out
    if [ -n "$5" ]; then
        out=$(wrk -t"$THREADS" -c"$4" -d"$DURATION" --latency -H "$5" "$3" 2>&1)
    else
        out=$(wrk -t"$THREADS" -c"$4" -d"$DURATION" --latency "$3" 2>&1)
    fi

    local rps avg p99 xfer sock non2xx
    rps=$(echo "$out"  | awk '/^Requests\/sec:/ {print $2}')
    avg=$(echo "$out"  | awk '$1 == "Latency" {print $2; exit}')
    p99=$(echo "$out"  | awk '$1 == "99%" {print $2}')
    xfer=$(echo "$out" | awk '/^Transfer\/sec:/ {print $2}')
    # 소켓 에러(connect/read/write/timeout 합) + 2xx/3xx 아닌 응답 수
    sock=$(echo "$out" | awk '/Socket errors:/ {gsub(",", ""); print $4 + $6 + $8 + $10}')
    non2xx=$(echo "$out" | awk '/Non-2xx or 3xx/ {print $NF}')

    echo "$1,$2,$4,$6,${rps:-0},$(to_ms "${avg:-0}"),$(to_ms "${p99:-0}"),${xfer:-0},$(( ${sock:-0} + ${non2xx:-0} ))" >> "$CSV"
    printf "  %-12s %-5s c=%-4s round %s: %10s req/s  avg %8s  p99 %8s\n" \
        "$1" "$2" "$4" "$6" "${rps:-?}" "${avg:-?}" "${p99:-?}"
}

# ---------- 측정 ----------
echo "# ${ROUNDS} rounds x ${DURATION}, wrk -t${THREADS}"
for sc in "${SCENARIOS[@]}"; do
    IFS='|' read -r name path conns header <<< "$sc"
    echo "[$name] path=$path conns=$conns ${header:+header=\"$header\"}"
    for r in $(seq 1 "$ROUNDS"); do
        # 라운드마다 HTTP/HTTPS 순서를 번갈아 바꿔서 순서 효과(캐시 예열 등)를 줄임
        if [ $((r % 2)) -eq 1 ]; then
            run_one "$name" http  "$HTTP$path"  "$conns" "$header" "$r"
            run_one "$name" https "$HTTPS$path" "$conns" "$header" "$r"
        else
            run_one "$name" https "$HTTPS$path" "$conns" "$header" "$r"
            run_one "$name" http  "$HTTP$path"  "$conns" "$header" "$r"
        fi
    done
done

# 측정 중 서버가 모은 통계 (핸드셰이크 평균 시간 등)
curl -s "$HTTP/stat" > "bench_results/tls_${STAMP}_stat.json"

# ---------- 요약 (시나리오별 평균, HTTPS/HTTP 비율) ----------
{
    echo "# HTTP vs HTTPS benchmark ($STAMP)"
    echo
    echo "- ${ROUNDS} rounds x ${DURATION}, wrk -t${THREADS}, 'make bench' (-O2)"
    echo "- raw data: \`$CSV\`, server stats: \`bench_results/tls_${STAMP}_stat.json\`"
    echo
    echo "| scenario | conns | HTTP req/s | HTTPS req/s | HTTPS/HTTP | HTTP p99 (ms) | HTTPS p99 (ms) | errors |"
    echo "|---|---|---|---|---|---|---|---|"
    awk -F, 'NR > 1 {
        k = $1; key[k] = 1; conns[k] = $3
        n[k, $2]++; rps[k, $2] += $5; p99[k, $2] += $7; err[k] += $9
        if (!(k in ord)) { ord[k] = ++cnt; name[cnt] = k }
    } END {
        for (i = 1; i <= cnt; i++) {
            k = name[i]
            hr = rps[k, "http"] / n[k, "http"]; sr = rps[k, "https"] / n[k, "https"]
            printf "| %s | %s | %.0f | %.0f | %.1f%% | %.2f | %.2f | %d |\n", k, conns[k], hr, sr,
                   (hr > 0 ? sr / hr * 100 : 0),
                   p99[k, "http"] / n[k, "http"], p99[k, "https"] / n[k, "https"], err[k]
        }
    }' "$CSV"
} > "$MD"

echo
cat "$MD"
echo
echo "saved: $CSV, $MD"
