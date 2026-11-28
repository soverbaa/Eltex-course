#!/bin/bash

set -eu

DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$DIR"

TMP="$(mktemp -d)"
ALICE_FIFO="$TMP/alice.in"
BOB_FIFO="$TMP/bob.in"

ALICE_LOG="$TMP/alice.log"
BOB_LOG="$TMP/bob.log"

ALICE_PID=""
BOB_PID=""

cleanup() {
    [ -n "$ALICE_PID" ] && kill "$ALICE_PID" 2>/dev/null || true
    [ -n "$BOB_PID" ] && kill "$BOB_PID" 2>/dev/null || true

    [ -n "$ALICE_PID" ] && wait "$ALICE_PID" 2>/dev/null || true
    [ -n "$BOB_PID" ] && wait "$BOB_PID" 2>/dev/null || true

    exec 3>&- 2>/dev/null || true
    exec 4>&- 2>/dev/null || true

    rm -rf "$TMP"
}

trap cleanup EXIT INT TERM

PASS=0
FAIL=0

check() {
    if grep -Fq "$2" "$1"; then
        echo "[PASS] $3"
        PASS=$((PASS + 1))
    else
        echo "[FAIL] $3"
        FAIL=$((FAIL + 1))
    fi
}

wait_for() {
    file="$1"
    text="$2"

    i=0
    while [ "$i" -lt 50 ]; do
        if grep -Fq "$text" "$file"; then
            return 0
        fi

        sleep 0.1
        i=$((i + 1))
    done

    return 1
}

echo "=================================="
echo "     Тестирование UDP-чата"
echo "=================================="

if [ ! -x ./chat ]; then
    echo "[ERROR] Сначала выполните make"
    exit 1
fi

mkfifo "$ALICE_FIFO" "$BOB_FIFO"

./chat Alice < "$ALICE_FIFO" > "$ALICE_LOG" 2>&1 &
ALICE_PID=$!

exec 3> "$ALICE_FIFO"

sleep 0.5

./chat Bob < "$BOB_FIFO" > "$BOB_LOG" 2>&1 &
BOB_PID=$!

exec 4> "$BOB_FIFO"

if wait_for "$ALICE_LOG" "Bob подключился к чату"; then
    echo "[PASS] Обнаружение нового участника"
    PASS=$((PASS + 1))
else
    echo "[FAIL] Обнаружение нового участника"
    FAIL=$((FAIL + 1))
fi

printf "Привет от Alice\n" >&3

if wait_for "$BOB_LOG" "[Alice]: Привет от Alice"; then
    echo "[PASS] Передача сообщения Alice -> Bob"
    PASS=$((PASS + 1))
else
    echo "[FAIL] Передача сообщения Alice -> Bob"
    FAIL=$((FAIL + 1))
fi

printf "Привет от Bob\n" >&4

if wait_for "$ALICE_LOG" "[Bob]: Привет от Bob"; then
    echo "[PASS] Передача сообщения Bob -> Alice"
    PASS=$((PASS + 1))
else
    echo "[FAIL] Передача сообщения Bob -> Alice"
    FAIL=$((FAIL + 1))
fi

printf "/exit\n" >&3
wait "$ALICE_PID" || true
ALICE_PID=""

if wait_for "$BOB_LOG" "Alice покинул чат"; then
    echo "[PASS] Уведомление об отключении"
    PASS=$((PASS + 1))
else
    echo "[FAIL] Уведомление об отключении"
    FAIL=$((FAIL + 1))
fi

printf "/exit\n" >&4
wait "$BOB_PID" || true
BOB_PID=""

echo
echo "=================================="
echo "Результат: $PASS PASS / $FAIL FAIL"
echo "=================================="

[ "$FAIL" -eq 0 ]
