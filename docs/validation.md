# 外部プロジェクトでの動作確認

Haya のルートで、配布バイナリから `make CC=false self` を実行しておきます。ソース版を使う場合は `make -j4 bootstrap` から始めてください。以下の外部ソースやテストデータは任意です。Haya 本体のビルドには使いません。検査プログラムは指定したローカルファイルを使用し、ネットワークに接続しません。

## SQLite 3.55.0

[公式 amalgamation](https://sqlite.org/2026/sqlite-amalgamation-3550000.zip) の ZIP の SHA-256 は `c3408626159420e3096ff78825648787eb92e3e1250ecbae1ea096cfeb1fd782` です。展開したディレクトリを指定します。

```sh
db=/path/to/sqlite-amalgamation-3550000
./haya -static -I"$db" -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION \
  examples/sqlite/main.c "$db/sqlite3.c" -lm -o build/sqlite-check
./build/sqlite-check
# HAYA-SQLITE-OK SQLite 3.55.0 rows=1000 sum=500500 integrity=ok
python3 bench/sqlite.py "$db"
```

上の静的プログラムは内蔵ランタイムで動きます。[Linux の起動検査](linux.md) でも同じプログラムを使用します。最後のコマンドは上流の `shell.c` と `sqlite3.c` を Haya とホストの `cc` でそれぞれコンパイルし、glibc で動作する CLI を2つ作ります。各 CLI で25,000行の挿入、UTF-8 の集計、ウィンドウ関数、トランザクション、`VACUUM`、整合性検査を実行して期待値と照合します。オプションで[コンパイル時間の計測](../bench/README.md)も行えます。

## Lua 5.4.9

[Lua のソース](https://www.lua.org/ftp/lua-5.4.9.tar.gz) と [同じ版のテスト](https://www.lua.org/tests/lua-5.4.9-tests.tar.gz) を未展開のまま同じディレクトリに置きます。[検査プログラム](../tests/lua/run.py) が両ファイルの SHA-256 を照合してから一時ディレクトリに展開します。

```sh
lua=/path/to/archives
python3 tests/lua/run.py "$lua"
python3 tests/lua/run.py "$lua" --internal
```

`PATH` を空にして、静的 ELF にインタープリターとライブラリを組み込みます。動的ローダーと動的セクションが含まれないことも検査します。既定は公式テストの基本モードです。`--internal` は公式の `ltests.c` を追加し、内部 API とメモリ検査を有効にしたポータブルモードで実行します。

### 共有ライブラリとしての検査

GNU Readline 8 の共有ライブラリ、開発用ヘッダーと glibc が必要です。[共有版の検査](../tests/lua/shared.py) は `liblua.so`、PIE インタープリターとテスト用モジュール5個を Haya 単独で生成します。実行時は公式テストがシェルを呼び出します。

```sh
python3 -B tests/lua/shared.py "$lua" --internal --runtime-system
```

`--runtime-system` は [内蔵の system 関数](../rt/system.c) をインタープリターにリンクします。検証した環境では glibc の `system` がコマンド成功後にも `errno` に `ENOSYS` を残し、Lua のファイル入出力テストに影響したため指定しました。省略すると glibc 版が使われます。ヘッダーの場所は `--readline /path/to/include/readline` で変更できます。

## zlib 1.4

[zlib 1.4](https://zlib.net/zlib-1.4.tar.xz) の tar.xz の SHA-256 は `4f11c512053d7bab8d9e9b89bde3575add3e4c50a383b42ef6cb837035fc5a7c` です。展開したソースを指定します。

```sh
python3 tests/compat/check_zlib.py /path/to/zlib-1.4
```

空の `PATH` で15個の C ソースを部分リンクし、上流の4個のプログラムを静的リンクします。`example` と `infcover` を実行し、`minigzip` と `zpipe` の圧縮と展開を Python の `gzip`、`zlib` と相互に照合します。空データ、UTF-8、バッファの境界サイズなど144通りを検査します。

## 生成したプログラムの差分検査

```sh
python3 tests/differential/run.py --cases 1024 --seed 32167
python3 tests/differential/csmith.py --ubsan --seed 1 --cases 768
python3 tests/differential/csmith.py --strict-float --seed 769 --cases 256
```

1行目はプロジェクト内の C11 生成器を使います。後の2行では Csmith 2.3.0、`csmith.h` と UBSan 対応のホスト C コンパイラを使います。`--csmith` で実行ファイル、`--include` でヘッダーのディレクトリを指定できます。`--strict-float` では Csmith が生成したバイト比較関数へのポインタ渡しに、両処理系で同じ `(char *)` の明示的な変換を追加します。

参照プログラムは `cc -O0`、比較する Haya は `-O0`、`-O2`、`-O2 -static` の3方式です。参照側で時間切れになった入力や、検査対象の未定義動作を UBSan が検出した入力は合格数に含めません。Haya 側の時間切れ、異常終了、出力の不一致は失敗となり、入力を `build/csmith/case-番号.c` に保存します。
