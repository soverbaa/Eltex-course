#!/bin/bash

set -euo pipefail

TMP_DIR=$(mktemp -d)

BROKER_PID=""
SUB1_PID=""
SUB2_PID=""

cleanup() {
    if [[ -n "$SUB1_PID" ]] && kill -0 "$SUB1_PID" 2>/dev/null; then
        kill -INT "$SUB1_PID" 2>/dev/null || true
    fi

    if [[ -n "$SUB2_PID" ]] && kill -0 "$SUB2_PID" 2>/dev/null; then
        kill -INT "$SUB2_PID" 2>/dev/null || true
    fi

    if [[ -n "$BROKER_PID" ]] && kill -0 "$BROKER_PID" 2>/dev/null; then
        kill -INT "$BROKER_PID" 2>/dev/null || true
    fi

    if [[ -n "$SUB1_PID" ]]; then
        wait "$SUB1_PID" 2>/dev/null || true
    fi

    if [[ -n "$SUB2_PID" ]]; then
        wait "$SUB2_PID" 2>/dev/null || true
    fi

    if [[ -n "$BROKER_PID" ]]; then
        wait "$BROKER_PID" 2>/dev/null || true
    fi

    rm -rf "$TMP_DIR"
}

trap cleanup EXIT

pass() {
    echo "[PASS] $1"
}

fail() {
    echo "[FAIL] $1"

    echo
    echo "========== BROKER LOG =========="
    cat "$TMP_DIR/broker.log"

    echo
    echo "========== SUBSCRIBER 1 LOG =========="
    cat "$TMP_DIR/sub1.log"

    echo
    echo "========== SUBSCRIBER 2 LOG =========="
    cat "$TMP_DIR/sub2.log"

    exit 1
}

wait_for_message() {
    local file="$1"
    local message="$2"

    for _ in {1..50}; do
        if grep -Fq "$message" "$file"; then
            return 0
        fi

        sleep 0.1
    done

    return 1
}

echo "=================================="
echo "   Тестирование Publisher-Broker-Subscriber"
echo "=================================="

# 1. Запуск брокера

./broker -b > "$TMP_DIR/broker.log" 2>&1 &
BROKER_PID=$!

sleep 1

if ! kill -0 "$BROKER_PID" 2>/dev/null; then
    cat "$TMP_DIR/broker.log"
    fail "Брокер не запустился"
fi

pass "Запуск брокера"

# 2. Запуск двух подписчиков

./subscriber -s news sports > "$TMP_DIR/sub1.log" 2>&1 &
SUB1_PID=$!

./subscriber -s news > "$TMP_DIR/sub2.log" 2>&1 &
SUB2_PID=$!

# Даём брокеру время обработать подписки
sleep 2

if ! kill -0 "$SUB1_PID" 2>/dev/null; then
    fail "Первый подписчик завершился неожиданно"
fi

if ! kill -0 "$SUB2_PID" 2>/dev/null; then
    fail "Второй подписчик завершился неожиданно"
fi

pass "Запуск двух подписчиков"

# 3. Отправка сообщения в тему news

printf 'news-message\n' | ./publisher -p news

if ! wait_for_message "$TMP_DIR/sub1.log" "[news] news-message"; then
    fail "Первый подписчик не получил сообщение news"
fi

if ! wait_for_message "$TMP_DIR/sub2.log" "[news] news-message"; then
    fail "Второй подписчик не получил сообщение news"
fi

pass "Доставка сообщения двум подписчикам темы news"

# 4. Проверка подписки на несколько тем

printf 'sports-message\n' | ./publisher -p sports

if ! wait_for_message "$TMP_DIR/sub1.log" "[sports] sports-message"; then
    fail "Первый подписчик не получил сообщение sports"
fi

sleep 0.3

if grep -Fq "[sports] sports-message" "$TMP_DIR/sub2.log"; then
    fail "Второй подписчик получил сообщение чужой темы"
fi

pass "Фильтрация сообщений по темам"

# 5. Завершение второго подписчика

kill -INT "$SUB2_PID"
wait "$SUB2_PID" || true
SUB2_PID=""

pass "Завершение подписчика"

# 6. Проверка работы после отписки

printf 'after-unsubscribe\n' | ./publisher -p news

if ! wait_for_message "$TMP_DIR/sub1.log" "[news] after-unsubscribe"; then
    fail "Первый подписчик не получил сообщение после отписки второго"
fi

pass "Работа после отписки подписчика"

# 7. Завершение брокера

kill -INT "$BROKER_PID"
wait "$BROKER_PID"
BROKER_PID=""

# Брокер должен завершить оставшегося подписчика сигналом
if wait "$SUB1_PID"; then
    SUB1_STATUS=0
else
    SUB1_STATUS=$?
fi

SUB1_PID=""

if [[ "$SUB1_STATUS" -ne 0 ]]; then
    fail "Подписчик завершился с ошибкой после остановки брокера"
fi

pass "Завершение брокера и подписчика"

echo "=================================="
echo "Все тесты успешно пройдены!"
echo "=================================="
