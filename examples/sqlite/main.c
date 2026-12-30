/* Build with sqlite3.c, -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -lm. */
#include "sqlite3.h"
#include <stdio.h>
#include <string.h>

int main(void) {
    sqlite3 *db;
    sqlite3_stmt *query;
    const char *setup =
        "BEGIN;"
        "CREATE TABLE numbers(id INTEGER PRIMARY KEY, label TEXT);"
        "WITH RECURSIVE seq(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM seq WHERE n<1000)"
        " INSERT INTO numbers SELECT n, CASE n%2 WHEN 0 THEN '偶数' ELSE '奇数' END FROM seq;"
        "CREATE INDEX by_label ON numbers(label);"
        "COMMIT;"
        "BEGIN; DELETE FROM numbers WHERE label='偶数'; ROLLBACK;";
    if (sqlite3_open(":memory:", &db) != SQLITE_OK)
        return 1;
    if (sqlite3_exec(db, setup, NULL, NULL, NULL) != SQLITE_OK)
        return 2;
    const char *sql = "SELECT count(*), sum(id), sum(label='偶数') FROM numbers INDEXED BY by_label";
    if (sqlite3_prepare_v2(db, sql, -1, &query, NULL) != SQLITE_OK ||
        sqlite3_step(query) != SQLITE_ROW)
        return 3;
    int rows = sqlite3_column_int(query, 0);
    int sum = sqlite3_column_int(query, 1);
    int evens = sqlite3_column_int(query, 2);
    if (sqlite3_finalize(query) != SQLITE_OK || rows != 1000 || sum != 500500 || evens != 500)
        return 4;

    if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &query, NULL) != SQLITE_OK ||
        sqlite3_step(query) != SQLITE_ROW)
        return 5;
    const char *result = (const char *)sqlite3_column_text(query, 0);
    if (!result || strcmp(result, "ok") || sqlite3_step(query) != SQLITE_DONE)
        return 6;
    if (sqlite3_finalize(query) != SQLITE_OK || sqlite3_close(db) != SQLITE_OK)
        return 7;
    printf("HAYA-SQLITE-OK SQLite %s rows=%d sum=%d integrity=ok\n", sqlite3_libversion(), rows, sum);
    return 0;
}
