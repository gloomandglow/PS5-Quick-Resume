/* qr_menu: helper for the switcher's Recent games list. A separate program on purpose: it holds the
 * database code, and if it ever fails the guard (qr_switchd) is not affected.
 *
 * Finding (2026-12-25): the switcher lists the titles whose lastPlayedDate is set in the console's
 * app database, newest lastPlayedIndex first, and reads the database each time the menu is opened.
 * Some titles never get a played-record from the system, so they never show up there.
 *
 * No polling. It sleeps on a UDP socket bound to 127.0.0.1:9135 (this console only). The guard sends
 * one small message, the process id as text, when it has decided for a game (3 s after the game
 * became current: a start or a wake). For that process this takes the title (sceKernelGetAppInfo)
 * and, if the database marks the title as a game (tbl_contentinfo categoryType 0, appType 1), stamps
 * it as played now, for every user that has the title:
 *   tbl_iconinfo_<user>: lastPlayedDate, lastPlayedDateOnConsole, recentActivityDatePlayedOrPurchased = now (UTC),
 *                        lastPlayedIndex = highest in that table + 1
 *   tbl_concepticoninfo_<user>: lastPlayedDate, lastPlayedDateOnConsole = now
 * v2: it also shows which game is frozen. Messages are "run <pid>", "frozen <pid>", "gone <pid>".
 * A frozen game gets " (Frozen)" after its name (tbl_iconinfo_<user>.titleName, the name the
 * switcher and the home screen show); it is taken off when the game runs again or is gone, and
 * from every name when this program starts (in case the console went off while a game was marked).
 * v4: message "clear" (sent by the guard at the start of a switch) takes the mark off every name.
 * One transaction per message, SQLite's own locking, 5 s busy wait. Nothing else is written.
 * The message "stop" ends it; so does a restart of the console. Log: /mnt/ext1/quickresume/qr_menu.log */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "../third_party/sqlite/sqlite3.h"

#define DIR_ "/mnt/ext1/quickresume"
#define DB   "/system_data/priv/mms/app.db"
#define PORT 9135

int sceKernelGetAppInfo(pid_t pid, void *info);

static int g_log = -1;
static void say(const char *fmt, ...) {
  char msg[400], line[460];
  struct timespec t;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  clock_gettime(CLOCK_MONOTONIC, &t);
  int n = snprintf(line, sizeof(line), "menu: [%lld.%03ld] %s\n", (long long)t.tv_sec, t.tv_nsec / 1000000, msg);
  (void)write(1, line, (size_t)n);
  if(g_log >= 0) {
    (void)write(g_log, line, (size_t)n);
    fsync(g_log);
  }
}

/* A title id in the app info: 4 capitals, 5 digits, then a zero byte. */
static int title_of(pid_t pid, char *out) {
  uint8_t raw[256];
  memset(raw, 0, sizeof(raw));
  if(sceKernelGetAppInfo(pid, raw)) return 1;
  for(size_t i = 0; i + 10 <= sizeof(raw); i++) {
    int ok = raw[i + 9] == 0;
    for(int k = 0; ok && k < 9; k++) ok = k < 4 ? (raw[i + k] >= 'A' && raw[i + k] <= 'Z') : (raw[i + k] >= '0' && raw[i + k] <= '9');
    if(ok) {
      memcpy(out, raw + i, 10);
      return 0;
    }
  }
  return 1;
}

static int exec1(sqlite3 *db, const char *sql, const char *a, const char *b) {
  sqlite3_stmt *st = NULL;
  if(sqlite3_prepare_v2(db, sql, -1, &st, NULL)) return -1;
  if(a) sqlite3_bind_text(st, 1, a, -1, SQLITE_STATIC);
  if(b) sqlite3_bind_text(st, 2, b, -1, SQLITE_STATIC);
  int rc = sqlite3_step(st);
  sqlite3_finalize(st);
  return rc == SQLITE_DONE || rc == SQLITE_ROW ? 0 : -1;
}

/* 1 = the database says this title is a game, 0 = not, -1 = error. */
static int is_game(sqlite3 *db, const char *title) {
  sqlite3_stmt *st = NULL;
  int r = -1;
  if(sqlite3_prepare_v2(db, "select count(*) from tbl_contentinfo where titleId=?1 and categoryType=0 and appType=1", -1, &st, NULL)) return -1;
  sqlite3_bind_text(st, 1, title, -1, SQLITE_STATIC);
  if(sqlite3_step(st) == SQLITE_ROW) r = sqlite3_column_int(st, 0) > 0;
  sqlite3_finalize(st);
  return r;
}

/* One job on the database, in one transaction, for every user that has the title:
 *   what 1 (game runs):    stamp the played-record, and take " (Frozen)" off the name
 *   what 2 (game frozen):  put " (Frozen)" after the name (tbl_iconinfo_<user>.titleName, the field the
 *                          switcher and the home screen show; tested 2026-12-25)
 *   what 3 (game gone):    take " (Frozen)" off the name
 *   what 4 (clean up):     take " (Frozen)" off every name (title not used)
 * Returns rows changed (>= 0), -1 on error (then nothing is changed), -2 = not a game. */
#define MARK " (Frozen)" /* 9 characters */
static int db_job(const char *title, int what) {
  sqlite3 *db = NULL;
  char users[8][24], sql[700];
  int nu = 0, bad = 0, rows = 0;
  if(sqlite3_open_v2(DB, &db, SQLITE_OPEN_READWRITE, NULL)) {
    sqlite3_close(db);
    return -1;
  }
  sqlite3_busy_timeout(db, 5000);
  if(what != 4) {
    int g = is_game(db, title);
    if(g != 1) {
      sqlite3_close(db);
      return g ? -1 : -2;
    }
  }
  sqlite3_stmt *st = NULL;
  if(!sqlite3_prepare_v2(db, "select substr(name, 14) from sqlite_master where type='table' and name like 'tbl\\_iconinfo\\_%' escape '\\'", -1, &st, NULL)) {
    while(sqlite3_step(st) == SQLITE_ROW && nu < 8) {
      const char *u = (const char *)sqlite3_column_text(st, 0);
      if(u && strlen(u) < sizeof(users[0]) && strspn(u, "0123456789") == strlen(u)) strcpy(users[nu++], u);
    }
    sqlite3_finalize(st);
  }
  if(!nu || exec1(db, "BEGIN IMMEDIATE", NULL, NULL)) {
    sqlite3_close(db);
    return -1;
  }
  for(int i = 0; i < nu && !bad; i++) {
    const char *u = users[i];
    if(what == 1) {
      /* v3: the number comes from the system's own counter (tbl_version, played_index), which is
       * moved on first; before, the system's next own stamp would have got a number below ours. */
      if(i == 0) {
        for(int j = 0; j < nu && !bad; j++) {
          snprintf(sql, sizeof(sql), "update tbl_version set status=(select max(lastPlayedIndex) from tbl_iconinfo_%s) where category='played_index' "
                                     "and status<(select coalesce(max(lastPlayedIndex),0) from tbl_iconinfo_%s)", users[j], users[j]);
          bad |= exec1(db, sql, NULL, NULL);
        }
        bad |= exec1(db, "update tbl_version set status=status+1 where category='played_index'", NULL, NULL);
      }
      snprintf(sql, sizeof(sql),
               "update tbl_iconinfo_%s set lastPlayedDate=strftime('%%Y-%%m-%%d %%H:%%M:%%f','now'), lastPlayedDateOnConsole=strftime('%%Y-%%m-%%d %%H:%%M:%%f','now'), "
               "recentActivityDatePlayedOrPurchased=strftime('%%Y-%%m-%%d %%H:%%M:%%f','now'), "
               "lastPlayedIndex=(select status from tbl_version where category='played_index') where titleId=?1", u);
      bad |= exec1(db, sql, title, NULL);
      rows += sqlite3_changes(db);
      snprintf(sql, sizeof(sql),
               "update tbl_concepticoninfo_%s set lastPlayedDate=strftime('%%Y-%%m-%%d %%H:%%M:%%f','now'), lastPlayedDateOnConsole=strftime('%%Y-%%m-%%d %%H:%%M:%%f','now') "
               "where localConceptId=(select localConceptId from tbl_iconinfo_%s where titleId=?1)", u, u);
      bad |= exec1(db, sql, title, NULL);
    }
    if(what == 2) {
      snprintf(sql, sizeof(sql), "update tbl_iconinfo_%s set titleName=titleName||'" MARK "' where titleId=?1 and titleName not like '%%" MARK "'", u);
      bad |= exec1(db, sql, title, NULL);
      rows += sqlite3_changes(db);
    }
    if(what == 1 || what == 3) {
      snprintf(sql, sizeof(sql), "update tbl_iconinfo_%s set titleName=substr(titleName,1,length(titleName)-9) where titleId=?1 and titleName like '%%" MARK "'", u);
      bad |= exec1(db, sql, title, NULL);
      if(what == 3) rows += sqlite3_changes(db);
      /* v3: when a game is activated the system copies its titleName into its concept's
       * primaryTitleName, mark and all, and the switcher shows that copy (found 2026-12-25). */
      snprintf(sql, sizeof(sql), "update tbl_concepticoninfo_%s set primaryTitleName=substr(primaryTitleName,1,length(primaryTitleName)-9) "
                                 "where primaryTitleId=?1 and primaryTitleName like '%%" MARK "'", u);
      bad |= exec1(db, sql, title, NULL);
      if(sqlite3_changes(db)) rows += 100; /* 100+ in the log = the concept's copy was cleaned too */
    }
    if(what == 4) {
      snprintf(sql, sizeof(sql), "update tbl_iconinfo_%s set titleName=substr(titleName,1,length(titleName)-9) where titleName like '%%" MARK "'", u);
      bad |= exec1(db, sql, NULL, NULL);
      rows += sqlite3_changes(db);
      snprintf(sql, sizeof(sql), "update tbl_concepticoninfo_%s set primaryTitleName=substr(primaryTitleName,1,length(primaryTitleName)-9) where primaryTitleName like '%%" MARK "'", u);
      bad |= exec1(db, sql, NULL, NULL);
      rows += sqlite3_changes(db);
    }
  }
  if(bad || exec1(db, "COMMIT", NULL, NULL)) {
    exec1(db, "ROLLBACK", NULL, NULL);
    rows = -1;
  }
  sqlite3_close(db);
  return rows;
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  signal(SIGHUP, SIG_IGN);
  signal(SIGTERM, SIG_IGN);
  signal(SIGINT, SIG_IGN);
  mkdir(DIR_, 0777);
  g_log = open(DIR_ "/qr_menu.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(PORT);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if(s >= 0 && bind(s, (struct sockaddr *)&a, sizeof(a))) { /* v3: an older helper has the port: ask it to stop, try again */
    (void)sendto(s, "stop", 4, 0, (struct sockaddr *)&a, sizeof(a));
    say("an older helper is running, asked it to stop");
    close(s);
    sleep(2);
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if(s >= 0 && bind(s, (struct sockaddr *)&a, sizeof(a))) {
      close(s);
      s = -1;
    }
  }
  if(s < 0) {
    say("STOP: cannot listen on 127.0.0.1:%d", PORT);
    return 1;
  }
  say("start, waiting for the guard's messages on 127.0.0.1:%d", PORT);
  printf("WAITING. Log: " DIR_ "/qr_menu.log\n");
  say("clean up: \"" MARK "\" taken off %d names left over from before", db_job("", 4));
  static struct { int pid; char title[12]; } known[16];
  int next = 0;
  for(;;) {
    char msg[48];
    ssize_t n = recv(s, msg, sizeof(msg) - 1, 0);
    if(n <= 0) continue;
    msg[n] = 0;
    if(!strncmp(msg, "stop", 4)) break;
    if(!strncmp(msg, "clear", 5)) { /* v4: start of a switch: every mark off, before the menu takes the next active game's name */
      say("clear: \"" MARK "\" taken off %d names", db_job("", 4));
      continue;
    }
    /* "run <pid>", "frozen <pid>", "gone <pid>"; a bare number means run */
    int what = !strncmp(msg, "frozen ", 7) ? 2 : !strncmp(msg, "gone ", 5) ? 3 : 1;
    const char *num = strchr(msg, ' ');
    int pid = atoi(num ? num + 1 : msg);
    char title[12] = "";
    for(int i = 0; i < 16; i++)
      if(known[i].pid == pid && pid > 1) memcpy(title, known[i].title, sizeof(title));
    if(!title[0]) { /* first time we hear of this process: ask the system (not possible once it is gone) */
      if(pid < 2 || title_of(pid, title)) {
        say("no title for \"%s\", nothing written", msg);
        continue;
      }
      known[next].pid = pid;
      memcpy(known[next].title, title, sizeof(title));
      next = (next + 1) % 16;
    }
    int rc = db_job(title, what);
    say("%s %s (pid %d): %s, rows %d", what == 1 ? "runs" : what == 2 ? "frozen" : "gone", title, pid,
        rc >= 0 ? (what == 1 ? "played-record set, name plain" : what == 2 ? "name marked" : "name plain") : rc == -2 ? "not a game, left alone" : "DATABASE ERROR, nothing changed", rc);
  }
  close(s);
  say("stopped");
  return 0;
}
