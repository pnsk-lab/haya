# Haya C

Linux x86-64 用の、単一ファイルで動く C コンパイラです。C ソースから実行可能な ELF ファイルまでを、プリプロセッサ、構文解析器、型検査器、最適化器、機械語生成器、リンカーを通して直接生成します。これらの処理はすべて本プロジェクトで実装しています。

配布版の `haya` は静的リンク済みです。ヘッダー、起動コード、Linux 用の小さな C ランタイム、実数・複素数の数学ライブラリを内蔵しています。通常の x86-64 向けコンパイルとリンクは Haya 単独で完結し、GCC、Clang、LLVM、システムの `cpp`・`as`・`ld` を起動しません。

## まず動かす

実行ファイル入りのアーカイブを展開したら、`haya-0.1.0` ディレクトリで次を実行します。単体ファイルをダウンロードした場合は `chmod +x haya` で実行権を付けてください。

```sh
./haya --version
./haya -static examples/hello.c -o hello
./hello
# こんにちは、世界！
```

`haya` だけを別のディレクトリにコピーしても使えます。標準入力で C ソースを渡す例です。

```sh
./haya -static -o answer - <<'C'
#include <stdio.h>
int main(void) {
    printf("%d\n", 6 * 7);
    return 0;
}
C
./answer
# 42
```

### 並列ビルドと数学ライブラリ

```sh
./haya -j2 --stats -static examples/primes/main.c examples/primes/sieve.c -o primes
./primes 1000000
# pi(1000000) = 78498

./haya -static examples/stats.c -lm -o stats
printf '2 4 4 4 5 5 7 9\n' | ./stats
# n=8 mean=5.000000 stddev=2.000000
```

`-j4` は最大4プロセスで複数の C ファイルを処理します。リンカーには指定順で渡すので、アーカイブの検索順やコンストラクタの順序を維持します。標準入力・パイプからの入力や `-E` では直列処理を使います。通常は `-j1` です。

### Linux カーネルを作る

Linux 6.12 と 6.18 の `x86_64_defconfig` でカーネルとそれぞれ全9モジュールをビルドし、QEMU で起動を確認しました。次のコマンドは空の出力ディレクトリに `vmlinux`、`bzImage`、検査用の `root.cpio` とログを作ります。

```sh
make CC=false self
make CC=false linux-smoke LINUX_SRC=/path/to/linux-6.18 JOBS=4 LINUX_CONFIG=defconfig
```

標準構成では2 CPU、KASLR、モジュールの読み込みと取り外し、32ビット実行ファイルと vDSO を検査します。ゲストの PID 1 が Haya をソースから再ビルドし、元の実行ファイルと全バイトを比較して素数計算を実行します。`SQLITE_DIR=/path/to/sqlite-amalgamation-3550000` を付けると、ゲストで SQLite をコンパイルして SQL の整合性検査も行えます。

既定では Haya が Kbuild の `CC` と `HOSTCC` を担当し、カーネルとホストツールの C をコンパイルします。カーネルのアセンブルやリンクには GNU as、GNU ld などを使います。`LINUX_CONFIG` を省略すると、`tinyconfig` にシリアルコンソールや initramfs などを加えた軽量構成で検査します。依存ツール、設定、イメージの再検査は [Linux のビルドと起動](docs/linux.md) を参照してください。

## リンク方式

| コマンド | 生成するプログラム | 実行に必要なもの |
| --- | --- | --- |
| `./haya -static prog.c -o prog` | 内蔵ランタイムを使う静的 ELF | x86-64 の Linux カーネル |
| `./haya -static prog.c -lm -o prog` | 内蔵の実数・複素数関数もリンク | 同上 |
| `./haya prog.c -o prog` | システムの共有ライブラリを使う ELF | glibc と動的ローダー、指定した共有ライブラリ |
| `./haya -fPIE -pie prog.c -o prog` | ロード位置を変更できる実行ファイル | 同上 |
| `./haya -fPIC -shared code.c -o libcode.so` | ELF64 共有ライブラリ | 動的ローダーと、リンクしたライブラリ |
| `./haya -c prog.c -o prog.o` | System V AMD64 ABI の ELF64 オブジェクト | 最終リンクに Haya または互換のリンカー |

コンパイラ自身の依存関係はどの方式でも同じです。既定のリンクではインストール済みの `libc.so.6` を Haya が読み、必要な動的リンク情報を出力します。glibc にある POSIX API や pthreads を使う場合は、この方式を選んでください。`-static` はホストの開発用ファイルや動的ローダーがない環境でも使えます。

### 共有ライブラリを作る

素数計算を別のライブラリに分け、同じディレクトリにある実行ファイルから読み込む例です。どちらも内蔵リンカーで生成できます。

```sh
./haya -fPIC -shared examples/primes/sieve.c -Wl,-soname,libsieve.so,-z,defs -o libsieve.so
./haya -fPIE -pie examples/primes/main.c -L. -lsieve '-Wl,-rpath,$ORIGIN' -o primes
./primes 100000
# pi(100000) = 9592
```

`-Wl,-z,defs` でライブラリ作成時に未解決の強い参照を検出できます。プラグインが呼び出し元の関数を使う場合はこの指定を外し、呼び出し元に `-rdynamic` を付けてください。

## よく使うオプション

| 目的 | 指定方法 |
| --- | --- |
| 標準モード | `-std=c99`、`-std=c11`、`-std=c17`、対応する `gnu` モード（`c9x`/`gnu9x` などのエイリアスを含む）。既定は `gnu17` |
| 途中で止める | `-E` 前処理、`-dM` マクロ一覧、`-fsyntax-only` 構文・型検査、`-S` GNU AT&T 形式、`-c` オブジェクト、`-r` 部分リンク |
| ヘッダー・マクロ | `-I dir`、`-isystem dir`、`-include file`、`-DNAME=value`、`-UNAME`、`-nostdinc` |
| 最適化 | 既定で有効。`-O0` で無効化。`-O`、`-O1`、`-O2`、`-O3`、`-Os`、`-Og` は共通の最適化を有効化 |
| 調査 | `-g` で関数名・ソース行を DWARF 4 で出力。`-g0` で無効化。`-s` で実行ファイルのデバッグ情報と通常のシンボル表を除去 |
| 診断 | `-Werror` で警告をエラーに昇格、`-w` で抑制。`-Wno-pointer-sign`、`-Wframe-larger-than=2048` など |
| x86 拡張 | `-S -fasynchronous-unwind-tables`、`-foptimize-sibling-calls`、`-mcmodel=kernel`、`-mno-red-zone`、`-mno-sse` |
| i386 出力 | `-m32 -ffreestanding -c`／`-S`、`-m16 -ffreestanding -c`／`-S`、`-march=i386`／`-march=i686`、`-mregparm=0`〜`3` |
| Make 連携 | `-M`、`-MM`、`-MD`、`-MMD`、`-MF`、`-MP`、`-MT`、`-MQ`。組み込みヘッダーはファイル依存関係から除外 |
| リンク | `-L dir`、`-lfoo`、`-pthread`、`-rdynamic`、`-Wl,-rpath,dir`、`-Wl,--whole-archive`、`-Wl,--no-whole-archive` |
| 位置独立コード | `-fPIE` と `-pie` で動的 PIE、`-fPIC` で共有ライブラリ用のオブジェクト。TLS には `-ftls-model=local-exec` と `initial-exec` を指定可能 |
| 共有ライブラリ | `-shared`、`-fvisibility=hidden`、`-Wl,-soname,libfoo.so`、`-Wl,-Bsymbolic`、`-Wl,-Bsymbolic-functions` |
| 独自の起動処理 | `-ffreestanding`、`-mno-red-zone`、`-nostdlib`、`-nostartfiles`、`-nodefaultlibs`、`-e symbol` |
| 測定 | `--stats` で処理時間、トークン数、内部メモリ領域の使用量を標準エラーに表示 |

`--stats` のメモリ量はアリーナで要求されたバイト数から計算します。OS が報告する RSS とは異なります。並列時は親と最大のワーカーを分けて表示し、前処理・コンパイルの時間は各ファイルの合計も表示します。

### 分割コンパイルとデバッグ

```sh
./haya -j2 -g -MMD -c examples/primes/main.c examples/primes/sieve.c
./haya -r main.o sieve.o -o combined.o
./haya -static combined.o -o primes
./primes 100
# pi(100) = 25

# binutils があれば、アドレスをソース位置に戻せる
addr2line -f -e primes "$(nm primes | awk '$3 == "main" {print $1}')"
```

`-g` は関数と文の位置を記録します。最適化で消えた文のステップ実行、ローカル変数の型・値には対応していません。x86-64 のスタック巻き戻し用 CFI は `-S -fasynchronous-unwind-tables` で出力します。

## ビルドと再現性

### 既存の Haya から

```sh
make CC=false self
```

付属の静的バイナリを種にして、ランタイム、数学ライブラリ、リソース格納ツール、組み込みリソース、本体を作り直します。GNU Make、シェルと基本的なファイル操作コマンドを使います。`CC=false` でホストの C コンパイラを無効にした状態で実行できます。別のディレクトリにある既存版を使う場合は `make CC=false HAYA=/path/to/haya self` と指定します。

### ソースのみから

```sh
make -j4
make bootstrap
```

既存の Haya がない初回は、Linux x86-64 上の C11 コンパイラと開発用ヘッダーで `build/seed` を作ります。以降の C コードと埋め込みリソースは Haya が生成します。通常の `make` でも本体の第1世代と第2世代をバイト単位で照合します。`make bootstrap` は空の `PATH` で各部品と本体を再生成し、すべての一致を確認します。

```sh
make install PREFIX="$HOME/.local"
```

インストールするのは `bin/haya` だけです。`./haya --print-resource-dir` は内蔵リソースを使う場合に `@haya` と表示します。開発時は `HAYA_HOME` を設定して、その下の `include/` と `lib/` にあるファイルに切り替えられます。

## CIとリリース

GitHub Actions の `CI` は `main` への push と pull request で、セルフホスト再現性、i386/実モード出力、ELF32オブジェクトと `.a` 連携を検査します。`v*` または数字で始まるタグを push すると `Release` が `make package` を実行し、実行ファイル、ソースアーカイブ、実行ファイル同梱アーカイブと `SHA256SUMS` をGitHub Releaseへ登録します。

## 検証と計測

```sh
make test-fast
make -j4 test
make sanitize
make bench
make bench-self
make package
```

- `test-fast` は C の言語機能、前処理、組み込み関数、ヘッダー、数学関数、静的ランタイムを実行検証します。
- `test` はセルフホスト、他のコンパイラとの ABI 相互運用、生成した C プログラムの差分比較、誤入力の診断、ELF・アーカイブ・TLS、並列化、DWARF の検査も行います。Haya 自身を共有ライブラリ化した上で、PIE から同じ静的バイナリを再生成する検査も含みます。
- `sanitize` は Haya 本体をホストの AddressSanitizer と UndefinedBehaviorSanitizer で計装し、再ビルドと回帰テストを実行します。
- SQLite、Lua、zlib と Csmith を使った検査は [外部プロジェクトでの動作確認](docs/validation.md) に手順をまとめています。
- `bench` と `bench-self` で、合成した1ファイルのコンパイル時間、生成コードの実行時間、コンパイラ自身のビルド時間を分けて測れます。[測定手順](bench/README.md) を参照してください。
- `package` は `build/dist/` 以下に実行ファイル、ソースのみのアーカイブ、実行ファイル同梱版、`SHA256SUMS` を作ります。

テスト環境では Python 3、GNU coreutils、GCC とそのサニタイザー、GNU binutils を使用しています。i386 の実行試験には `qemu-i386`、実モードの検査には `qemu-system-i386` を使います。これらは配布バイナリで C をコンパイルする際には必要ありません。

## 対応範囲と制限

- 本体は Linux x86-64 で動作します。標準の出力はリトルエンディアン、LP64、System V AMD64 ABI です。内蔵リンカーは既定で ELF64 の固定アドレス実行ファイル `ET_EXEC`、`-pie` の指定で動的 PIE `ET_DYN` を作ります。静的 PIE は未対応です。
- x86-64 の関数に `ms_abi` と `sysv_abi` を指定できます。出力形式は ELF です。Windows 用の PE ファイルは生成しません。
- 実験的な i386 バックエンドは ILP32 の整数・ポインタ中心のフリースタンディング環境向けです。`-m32` は PIC も扱います。`-m16` は `.code16gcc` の実モード用です。既定の命令基準は i386 で、`-march=i686` を選ぶと CMPXCHG/CMPXCHG8B によるロックフリーなアトミック操作を使えます。`-c` は GNU as を呼んで ELF32 オブジェクトを作ります。複数オブジェクトは `ar rcs libfoo.a foo.o bar.o` のようにアーカイブでき、32ビット対応のリンカーで静的ライブラリとして使えます。i386 の浮動小数点 ABI、デバッグ・CFI 生成、内蔵リンカーによる ELF32 実行ファイル作成には対応していません。
- C11・C17 を中心に、構造体・共用体・ビットフィールド、可変長配列、可変引数、指示初期化、複合リテラル、`_Generic`、`_Complex`、`_Thread_local`、整数・ポインタのアトミック操作などを実装しています。規格完全準拠の認証は受けていません。`-std` は標準マクロや拡張の扱いを切り替えます。
- GNU 拡張では `typeof`、`__auto_type`、文式、計算型 goto、範囲指定、`cleanup`・`section`・`alias` などの属性を扱います。x86-64 では `__int128` の算術・引数・戻り値・可変引数を実装しています。128ビットのビットフィールドや switch、C23 の `_BitInt` は対象外です。
- x86-64 の GNU インラインアセンブリは整数演算、メモリ参照、一部の SSE/SSE2、`asm goto` を直接機械語にできます。ファイルスコープの小さな関数・データ定義も処理します。制約や修飾子には制限があり、AH〜BH、任意のインラインラベル、複雑なアセンブラ指令などには `-S` と外部アセンブラが必要です。
- アトミック操作は x86-64 および `-march=i686` で、自然整列した1・2・4・8バイトの整数とポインタを対象に、すべて逐次一貫性で実行します。TLS は既定で local-exec、`-fPIC` では initial-exec です。後者はプロセス起動時にロードされる共有ライブラリの TLS を扱えます。汎用の動的 TLS モデルは未対応です。
- `-static` の C ランタイムは単一スレッド用です。バッファ付き入出力、メモリ管理、文字列、UTF-8 変換、時刻、シグナル、非局所ジャンプ、Linux システムコールなどを実装しています。文字分類は主に ASCII、地域設定は C ロケール、時刻は UTC です。内蔵ヘッダーの宣言にはホストの libc でのみ利用できる API もあります。
- 浮動小数点では、複素除算のゼロの符号、`long double` の最大値に近い積の相殺、巨大な位相を持つ複素累乗などで他の処理系と差が生じることがあります。数学関数の全入力での正しい丸めや、浮動小数点例外環境の完全な再現は保証していません。

内部の処理経路、メモリの扱い、生成したコードを追う方法は [実装ガイド](docs/architecture.md) にまとめています。
