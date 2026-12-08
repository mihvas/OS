
#include <iostream>
#include <string>
#include <ctime>
#include <csignal>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <chrono>
#include <vector>
#include <algorithm>

#include "common.h"
#include "serial_port.h"

volatile std::sig_atomic_t working = 1;

const char* LOG_FILES[3] = {
    "log1.txt",
    "log2.txt",
    "log3.txt"
};

const int MAX_LINES = 10;
const int PERIODS[3] = {5, 10, 30};

// 19 символов даты + 3 разделителя + 12 температуры + '\n'
const int RECORD_SIZE = 35;

void signal_handler(int) {
    working = 0;
}

std::string make_record(std::time_t timestamp, double temperature) {
    std::tm time{};
    localtime_r(&timestamp, &time);

    char record[RECORD_SIZE + 1];

    std::strftime(record, 20, "%Y-%m-%d %H:%M:%S", &time);
    std::snprintf(record + 19, sizeof(record) - 19, " | %12.2f\n", temperature);

    return record;
}

std::time_t get_record_time(const char* record) {
    std::tm time{};
    strptime(record, "%Y-%m-%d %H:%M:%S", &time);
    return std::mktime(&time);
}

// Загрузка файла и поиск самой старой записи
int load_file(LogFile& log, const char* filename, int max_lines) {
    log.file = std::fopen(filename, "r+");

    if (!log.file) {
        log.file = std::fopen(filename, "w+");
        log.oldest = 0;
        return 0;
    }

    char record[RECORD_SIZE + 1];

    int count = 0;
    int oldest_index = 0;

    std::time_t oldest_time = 0;

    while (std::fgets(record, sizeof(record), log.file)) {
        std::time_t timestamp = get_record_time(record);

        if (std::strlen(record) != RECORD_SIZE ||
            record[RECORD_SIZE - 1] != '\n' ||
            timestamp == -1) {
            std::fclose(log.file);
            log.file = std::fopen(filename, "w+");
            log.oldest = 0;
            return 0;
        }

        if (count == 0 || timestamp < oldest_time) {
            oldest_time = timestamp;
            oldest_index = count;
        }

        count++;
    }

    if (count > max_lines) {
        std::fclose(log.file);
        log.file = std::fopen(filename, "w+");
        log.oldest = 0;
        return 0;
    }

    if (count < max_lines) {
        log.oldest = count;
        std::fseek(log.file, 0, SEEK_CUR);
        return count;
    }

    // Файл заполнен: находим позицию самой старой записи.
    rewind(log.file);

    for (int i = 0; i < oldest_index; i++) {
        std::fgets(record, sizeof(record), log.file);
    }

    log.oldest = oldest_index;

    // Подготавливаем поток к записи после чтения.
    std::fseek(log.file, 0, SEEK_CUR);

    return count;
}

// Запись в текущую позицию файла
void write_log(LogFile& log, double temperature) {
    std::string record = make_record(std::time(nullptr), temperature);

    std::fprintf(log.file, "%s", record.c_str());
    std::fflush(log.file);
}

// Перестановка двух блоков для хронологического порядка
void reorder_file(LogFile& log, int count, int max_lines) {
    if (count < max_lines || log.oldest == 0) {
        return;
    }

    size_t first_size = (max_lines - log.oldest) * RECORD_SIZE;
    size_t second_size = log.oldest * RECORD_SIZE;

    std::vector<char> first(first_size);
    std::vector<char> second(second_size);

    // Первый блок: oldest -> конец файла
    std::fseek(
        log.file,
        log.oldest * RECORD_SIZE,
        SEEK_SET
    );

    std::fread(first.data(), 1, first_size, log.file);

    // Второй блок: начало файла -> oldest
    rewind(log.file);

    std::fread(second.data(), 1, second_size, log.file);

    // Записываем блоки в хронологическом порядке
    rewind(log.file);

    std::fwrite(first.data(), 1, first_size, log.file);
    std::fwrite(second.data(), 1, second_size, log.file);

    std::fflush(log.file);

    log.oldest = 0;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: logger <serial_port>\n";
        return 1;
    }

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    int fd = open_serial_port(argv[1]);

    if (fd == -1) {
        return 1;
    }

    LogFile logs[3];
    int log_sizes[3];

    for (int i = 0; i < 3; i++) {
        log_sizes[i] = load_file(logs[i], LOG_FILES[i], MAX_LINES);
    }

    if (!logs[0].file || !logs[1].file || !logs[2].file) {
        std::cerr << "Cannot open log files\n";
        return 1;
    }

    double sums[3] = {};
    int counts[3] = {};

    using Clock = std::chrono::steady_clock;

    Clock::time_point start[3] = {
        Clock::now(),
        Clock::now(),
        Clock::now()
    };

    std::cout << "Logger started on " << argv[1] << '\n';

    while (working) {
        std::string line;

        if (serial_read_line(fd, line) == -1) {
            break;
        }

        char* end = nullptr;
        double temperature = std::strtod(line.c_str(), &end);

        if (end == line.c_str() ||
            *end != '\0' ||
            !std::isfinite(temperature)) {
            continue;
        }

        // Все три лога получают каждое измерение
        for (int i = 0; i < 3; i++) {
            sums[i] += temperature;
            counts[i]++;
        }

        Clock::time_point current = Clock::now();

        // Проверяем периоды всех трёх логов
        for (int i = 0; i < 3; i++) {
            if (current - start[i] >= std::chrono::seconds(PERIODS[i])) {
                if (counts[i] > 0) {
                    write_log(logs[i], sums[i] / counts[i]);

                    log_sizes[i] = std::min(log_sizes[i] + 1, MAX_LINES);

                    // Обновляем позицию следующей записи
                    logs[i].oldest = (logs[i].oldest + 1) % MAX_LINES;

                    // После заполнения переходим к началу файла
                    if (log_sizes[i] == MAX_LINES &&
                        logs[i].oldest == 0) {
                        rewind(logs[i].file);
                    }
                }

                sums[i] = 0;
                counts[i] = 0;

                start[i] = current;
            }
        }
    }

    // Возвращаем все заполненные файлы в хронологический порядок
    for (int i = 0; i < 3; i++) {
        reorder_file(logs[i], log_sizes[i], MAX_LINES);
    }

    std::cout << "Logger stopped\n";

    return 0;
}
