# Курсовые задания по C++

## Сборка и запуск тестов

cmake -S . -B build && cmake --build build
ctest --test-dir build --output-on-failure

Сборка с санитайзерами (ASan + UBSan):

cmake -S . -B build-san -DENABLE_SANITIZERS=ON && cmake --build build-san
ctest --test-dir build-san --output-on-failure

## Мой вариант (v = 7) — Задание 1 (jilog)

- A (числа): 1 — один тип (double); целые при |x| < 2^53 без дробной части; -0 выводится как -0
- B (дубликаты ключей): 2 — syntax_error с координатой начала ключа-дубликата
- C (допущения): 1 — разрешены //-комментарии вне строк
- D (не-ASCII при записи): 0 — UTF-8 как есть
- E (глубина по умолчанию): 64

### Контрольные документы (§5.1)

- КД-1 (B = 2): ЖИ-1: строка 4, столбец 35: недопустим дубликат ключа "unit"
- КД-2 (C = 1): ЖИ-1: строка 3, столбец 1: ожидалось значение, но встречен "]"

### Структура таблицы (C5, C6)

std::vector<std::pair<std::string, node>> (порядок вставки) + std::unordered_map<std::string, std::size_t> (поиск O(1)).
