#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
test_port="${PIP_TEST_PORT:-18088}"
tmp_dir="$(mktemp -d)"
server_pid=''
cleanup() {
    if [[ -n "$server_pid" ]]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    rm -f "$tmp_dir/server.log" "$tmp_dir/collector.log" "$tmp_dir/response.json"
    rmdir "$tmp_dir"
}
trap cleanup EXIT

./pip_server --port "$test_port" >"$tmp_dir/server.log" 2>&1 &
server_pid=$!
for _ in $(seq 1 50); do
    if curl --silent --fail "http://127.0.0.1:$test_port/api/status" >/dev/null; then break; fi
    sleep 0.1
done

curl --silent --fail "http://127.0.0.1:$test_port/" | grep 'PIP Monitor' >/dev/null
curl --silent --fail "http://127.0.0.1:$test_port/app.js" | grep 'selectedReadings' >/dev/null
curl --silent --fail "http://127.0.0.1:$test_port/styles.css" | grep '\.metric-grid' >/dev/null

printf '%s\n' \
  'Connected to USB Tag Reader.' \
  'TS:1531162525897 Drop:0 RX:656 TX:03378 RSSI:-34.50 CRC Data: 0c 32 01 6b 03 11 | light: 50 temp: 36.30 humidity: 785' \
  $'TS:1531162526062\tDrop:0\tRX:656\tTX:07000\tRSSI:-33.00\tBAD CRC\tData: 0c 32 01 6b 03 11  | light: 50 temp: 36.30 humidity: 785' \
  'TS:1531162526248 Drop:0 RX:656 TX:03378 RSSI:-32.50 CRC Data: 0c 1e 01 4f 03 5f | light: 30 temp: 33.50 humidity: 863' \
  'TS:1531162527240 Drop:0 RX:656 TX:09999 RSSI:-70.00 CRC Data: 00 00 00 | light: 12 temp: 21.20 humidity: 525' \
  | ./pip_collector --port "$test_port" >"$tmp_dir/collector.log"

curl --silent --fail "http://127.0.0.1:$test_port/api/readings" >"$tmp_dir/response.json"
python3 - "$tmp_dir/response.json" <<'PY'
import json, sys
with open(sys.argv[1], encoding='utf-8') as file:
    obj = json.load(file)
assert obj['total_packets'] == 3, obj
assert obj['rejected_packets'] == 1, obj
assert len(obj['readings']) == 3, obj
first = obj['readings'][0]
assert first['tag'] == '03378', first
assert first['rssi'] == -34.5, first
assert first['light'] == 50, first
assert first['temperature'] == 36.3, first
assert first['humidity'] == 785, first
assert first['demo'] is False, first
print('PASS: packet parsing, HTTP ingestion and JSON fields')
assert all(item['tag'] != '07000' for item in obj['readings']), obj
print('PASS: bad CRC packet counted and excluded from readings')
PY

curl --silent --fail "http://127.0.0.1:$test_port/api/readings?tag=09999" >"$tmp_dir/response.json"
python3 - "$tmp_dir/response.json" <<'PY'
import json, sys
with open(sys.argv[1], encoding='utf-8') as file:
    obj = json.load(file)
assert len(obj['readings']) == 1 and obj['readings'][0]['tag'] == '09999'
assert obj['rejected_packets'] == 1, obj
print('PASS: multi-tag filtering')
PY

curl --silent --fail "http://127.0.0.1:$test_port/api/status" >"$tmp_dir/response.json"
python3 - "$tmp_dir/response.json" <<'PY'
import json, sys
with open(sys.argv[1], encoding='utf-8') as file:
    obj = json.load(file)
assert obj['total_packets'] == 3 and obj['rejected_packets'] == 1, obj
PY

code="$(curl --silent --output /dev/null --write-out '%{http_code}' \
    -X POST "http://127.0.0.1:$test_port/api/readings" \
    -d 'tag=WRONG&rssi=-43&light=5&temperature=24&humidity=800')"
test "$code" = 400
echo 'PASS: invalid input rejected'
echo 'All tests passed.'
