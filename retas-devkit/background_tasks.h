#pragma once
#include <windows.h>

/* Per-Stylos service. All calls are thread safe. enqueue copies id and label.
   Try acquire until Granted or Cancelled. A NULL budget queries state only. A
   zero request reserves the entire configured pool. The provider releases its
   resources before finish, then drops its ticket with release. A running
   provider polls cancellation. */
#define RETAS_BACKGROUND_TASKS "retas.background-tasks.v1"
typedef enum {
  TaskQueued,
  TaskGranted,
  TaskStopping,
  TaskDone,
  TaskCancelled,
  TaskFailed
} TaskState;
typedef struct {
  DWORD threads, memory_mib, disk_mib;
  WCHAR directory[MAX_PATH];
} TaskBudget;
typedef void(WINAPI* TaskIndexFn)(DWORD index, void* context);
typedef struct {
  DWORD(WINAPI* enqueue)(const WCHAR* provider, const WCHAR* label,
                         int priority, DWORD threads, DWORD memory_mib,
                         DWORD disk_mib);
  TaskState(WINAPI* acquire)(DWORD ticket, TaskBudget* grant);
  void(WINAPI* progress)(DWORD ticket, DWORD done, DWORD total,
                         const WCHAR* detail);
  void(WINAPI* cancel)(DWORD ticket);
  /* TRUE if an explicit cancellation won the race with completion. */
  BOOL(WINAPI* finish)(DWORD ticket, TaskState result);
  void(WINAPI* release)(DWORD ticket);
  /* Off the UI thread, run indexed work using at most the granted number of
     shared pool threads. One synchronous group per ticket. Keep context
     alive and call finish only after this returns. FALSE on interruption. */
  BOOL(WINAPI* parallel)(DWORD ticket, DWORD count, TaskIndexFn run,
                         void* context);
  /* Temporarily withdraw an idle provider from admission while retaining its
     queue position. A granted provider may do this before starting any work. */
  void(WINAPI* set_ready)(DWORD ticket, BOOL ready);
} RetasBackgroundTasks;

/* Optional companion service. Register on init so the manager can display an
   idle plugin before its first ticket. The id is the same one used by enqueue. */
#define RETAS_BACKGROUND_PROVIDER "retas.background-provider.v1"
typedef BOOL(WINAPI* RetasRegisterBackgroundProvider)(const WCHAR* id,
                                                     const WCHAR* displayName);

/* Seal the ticket immediately before an irreversible file replacement.
   During final window destruction, a provider draining accepted work may
   also seal a still-queued ticket. Cancelled tickets can never be sealed. */
#define RETAS_BACKGROUND_COMMIT "retas.background-commit.v1"
typedef BOOL(WINAPI* RetasBeginCommit)(DWORD ticket, BOOL shutting_down);

/* Replace a waiting payload without creating a second history row. Returns
   FALSE once the ticket has been granted, cancelled or retired. */
#define RETAS_BACKGROUND_REVISE "retas.background-revise.v1"
typedef BOOL(WINAPI* RetasReviseQueued)(DWORD ticket, DWORD memory_mib,
                                        DWORD disk_mib);
