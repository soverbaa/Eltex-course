
#!/usr/bin/env bash
set -u

ROOT="$(cd "$(dirname "$0")" && pwd)"
TMP="$ROOT/test_tmp"

SERVER="$ROOT/server"
CLIENT="$ROOT/client"

PASS=0
FAIL=0

SERVER_PID=""
ALICE_PID=""
BOB_PID=""

cleanup() {
    [[ -n "$ALICE_PID" ]] && kill "$ALICE_PID" 2>/dev/null || true
    [[ -n "$BOB_PID" ]] && kill "$BOB_PID" 2>/dev/null || true
    [[ -n "$SERVER_PID" ]] && kill "$SERVER_PID" 2>/dev/null || true

    [[ -n "$ALICE_PID" ]] && wait "$ALICE_PID" 2>/dev/null || true
    [[ -n "$BOB_PID" ]] && wait "$BOB_PID" 2>/dev/null || true
    [[ -n "$SERVER_PID" ]] && wait "$SERVER_PID" 2>/dev/null || true

    rm -rf "$TMP"
}

trap cleanup EXIT

mkdir -p "$TMP/alice" "$TMP/bob"

pass() {
    echo "[PASS] $1"
    PASS=$((PASS + 1))
}

fail() {
    echo "[FAIL] $1"
    FAIL=$((FAIL + 1))
}

wait_for_text() {
    local file="$1"
    local text="$2"

    for _ in $(seq 1 50); do
        if grep -Fq "$text" "$file" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
    done

    return 1
}

echo "======================================"
echo "       Тестирование TCP-чата"
echo "======================================"

# 1. Проверка сборки
if ! make -C "$ROOT" clean all; then
    echo "[FAIL] Сборка проекта"
    exit 1
fi

pass "Сборка сервера и клиента"

# 2. Создание тестового файла
printf 'Это тестовый файл для TCP-чата.\nПроверка передачи данных.\n' \
    > "$TMP/alice/test.txt"

cp "$TMP/alice/test.txt" "$TMP/expected.txt"

# 3. Запуск сервера
"$SERVER" > "$TMP/server.log" 2>&1 &
SERVER_PID=$!

sleep 1

if kill -0 "$SERVER_PID" 2>/dev/null; then
    pass "Запуск TCP-сервера"
else
    fail "Запуск TCP-сервера"
    exit 1
fi

# 4. Подготовка каналов ввода клиентов
mkfifo "$TMP/alice.in" "$TMP/bob.in"

# Открываем FIFO на чтение и запись, чтобы не блокировать запуск
exec {ALICE_FD}<>"$TMP/alice.in"
exec {BOB_FD}<>"$TMP/bob.in"

# 5. Запуск Alice
(
    cd "$TMP/alice"
    exec "$CLIENT" Alice
) < "$TMP/alice.in" > "$TMP/alice.log" 2>&1 &
ALICE_PID=$!

sleep 0.5

# 6. Запуск Bob
(
    cd "$TMP/bob"
    exec "$CLIENT" Bob
) < "$TMP/bob.in" > "$TMP/bob.log" 2>&1 &
BOB_PID=$!

sleep 1

if kill -0 "$ALICE_PID" 2>/dev/null &&
   kill -0 "$BOB_PID" 2>/dev/null; then
    pass "Подключение двух клиентов"
else
    fail "Подключение двух клиентов"
fi

# 7. Проверка уведомлений о подключении
if wait_for_text "$TMP/alice.log" "Bob"; then
    pass "Уведомление Alice о подключении Bob"
else
    fail "Уведомление Alice о подключении Bob"
fi

# 8. Передача сообщения Alice -> Bob
printf 'Привет от Alice!\n' >&"$ALICE_FD"

if wait_for_text "$TMP/bob.log" "Привет от Alice!"; then
    pass "Передача сообщения Alice -> Bob"
else
    fail "Передача сообщения Alice -> Bob"
fi

# 9. Передача сообщения Bob -> Alice
printf 'Привет от Bob!\n' >&"$BOB_FD"

if wait_for_text "$TMP/alice.log" "Привет от Bob!"; then
    pass "Передача сообщения Bob -> Alice"
else
    fail "Передача сообщения Bob -> Alice"
fi

# 10. Передача файла
printf '/file test.txt\n' >&"$ALICE_FD"

if wait_for_text "$TMP/bob.log" "Получен файл от Alice"; then
    pass "Получение файла клиентом Bob"
else
    fail "Получение файла клиентом Bob"
fi

if wait_for_text "$TMP/alice.log" "Получен файл от Alice"; then
    pass "Получение файла отправителем Alice"
else
    fail "Получение файла отправителем Alice"
fi

# 11. Проверка содержимого файлов
if cmp -s "$TMP/expected.txt" "$TMP/bob/received_test.txt"; then
    pass "Корректность содержимого файла у Bob"
else
    fail "Корректность содержимого файла у Bob"
fi

if cmp -s "$TMP/expected.txt" "$TMP/alice/received_test.txt"; then
    pass "Корректность содержимого файла у Alice"
else
    fail "Корректность содержимого файла у Alice"
fi

# 12. Проверка отключения Alice
printf '/exit\n' >&"$ALICE_FD"

if wait_for_text "$TMP/bob.log" "Alice покинул чат"; then
    pass "Уведомление об отключении Alice"
else
    fail "Уведомление об отключении Alice"
fi

# 13. Завершение Bob
printf '/exit\n' >&"$BOB_FD"

exec {ALICE_FD}>&-
exec {BOB_FD}>&-

echo
echo "======================================"
echo "Результат: $PASS PASS / $FAIL FAIL"
echo "======================================"

if [[ "$FAIL" -eq 0 ]]; then
    exit 0
else
    exit 1
fi
