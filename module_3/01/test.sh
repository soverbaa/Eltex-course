#!/bin/bash
set -eu

DIR=$(mktemp -d)
trap 'rm -rf "$DIR"' EXIT

cp ./copier "$DIR/"
cd "$DIR"

echo "Проверка подготовки файлов..."

echo "Hello from first file" > first.txt
echo "Second test file" > second.txt
touch empty.txt
dd if=/dev/urandom of=binary.bin bs=1024 count=100 2>/dev/null

check_file() {
    cmp "$1" "$1.copy"
    echo "[OK] $1"
}

echo
echo "=== Тест pipe ==="

./copier first.txt second.txt empty.txt binary.bin

check_file first.txt
check_file second.txt
check_file empty.txt
check_file binary.bin

rm -f *.copy

echo
echo "=== Тест FIFO ==="

./copier -p channel first.txt second.txt empty.txt binary.bin

check_file first.txt
check_file second.txt
check_file empty.txt
check_file binary.bin

if [ -e channel.to_child ] || [ -e channel.to_parent ]; then
    echo "[FAIL] FIFO не удалены"
    exit 1
fi

echo "[OK] FIFO удалены"

echo
echo "Все тесты успешно пройдены!"
