// EN: hits.h - hit handling: CPU re-derivation and verification of every match, hit file writing, the
// EN: end-of-session (stop) report and the final save-and-report path shared by the main loop and the
// EN: console-control handler.
// RU: hits.h - работа с хитами: повторный вывод и проверка каждого совпадения на CPU, запись hit-файлов,
// RU: итоговый (stop) отчёт и общий путь сохранения и отчёта для главного цикла и обработчика консоли.
#ifndef SV_HITS_H
#define SV_HITS_H

#include <stddef.h>
#include <stdint.h>

#include "platform.h" // mutex_t
#include "pattern.h"  // Target
#include "status.h"   // StatusState

// EN: Guards the end-of-session report so it is written exactly once (main loop or console handler).
// RU: Защищает итоговый отчёт, чтобы он записывался ровно один раз (главный цикл или обработчик консоли).
extern mutex_t finish_lock;
// EN: Last stop report written (for the final console message).
// RU: Последний записанный stop-отчёт (для финального сообщения в консоли).
extern char g_stop_path[4096];

// EN: Records the active compute device name printed in stop reports.
// RU: Запоминает имя активного вычислительного устройства для stop-отчётов.
void hits_set_device_name(const char *name);
// EN: Records the active compute backend name ("cuda", "opencl", "cpu") for --dump metadata.
// RU: Запоминает имя активного бэкенда ("cuda", "opencl", "cpu") для метаданных --dump.
void hits_set_backend_name(const char *name);
// EN: Optional per-device breakdown text appended to stop-*.txt for multi-device runs.
// RU: Необязательная разбивка по устройствам для stop-*.txt при многоустройственном поиске.
void hits_set_devices_summary(const char *summary);

// EN: Human-readable effective pattern groups of one target for hit/stop files and --checkpoint-info.
// RU: Читаемые эффективные группы шаблонов цели для hit/stop-файлов и --checkpoint-info.
size_t target_desc(const Target *t, char *buf, size_t cap, size_t o);

// EN: Lock-free pre-filter returning 1 if pub_gpu matches any target (without deriving words).
// RU: Потокобезопасная предпроверка без блокировок: 1, если pub_gpu подходит хотя бы одной цели.
int candidate_matches_pub(const uint8_t pub_gpu[32]);
int candidate_matches_pub_snap(const uint8_t pub_gpu[32], const TargetSnapshot *snap);

// EN: Final CPU part for one derived private key: wallet address and target check. pub is the
// EN: Ed25519 public key computed on the GPU (handle_hit re-derives it on the CPU and compares).
// RU: Финальная часть на CPU для одного выведенного приватного ключа: адрес кошелька и проверка целей.
// RU: pub — публичный ключ Ed25519, вычисленный на GPU (handle_hit выводит его заново на CPU и сверяет).
void finish(const int *idx, int nw, const uint8_t priv[32], const uint8_t pub_gpu[32], uint64_t cand_index);

// EN: Saves the checkpoint and the stop report once (guarded by finish_lock), removes run.lock,
// EN: writes the terminal status.json record (without overlapping finish_lock and status_lock),
// EN: then outside a signal handler prints a summary and exits. in_handler != 0 skips printing,
// EN: exiting and live cursor snapshot refresh (console handler uses the retained snapshot).
// RU: Один раз сохраняет checkpoint и stop-отчёт (под finish_lock), удаляет run.lock, пишет
// RU: терминальную запись status.json (без пересечения finish_lock и status_lock), затем вне
// RU: обработчика сигналов печатает сводку и выходит. in_handler != 0 пропускает печать, выход и
// RU: обновление снимка курсоров (обработчик консоли использует retained-снимок).
// EN: Preallocates the stop-report buffer before installing signal/console handlers so
// EN: win_ctrl_handler never calls realloc() or die().
// RU: Предвыделяет буфер stop-отчёта до регистрации обработчиков сигналов/консоли,
// RU: чтобы win_ctrl_handler никогда не вызывал realloc() и die().
void hits_preallocate_stop_buffer(void);
void hits_preallocate_stop_buffer_for_snapshot(const TargetSnapshot *snap);

void save_all_and_report_status(const char *reason, StatusState final_state,
                                const char *status_reason, int in_handler);
void save_all_and_report(const char *reason, int in_handler);

#endif
