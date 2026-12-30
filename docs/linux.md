# Haya で Linux 6.12 と 6.18 をビルドして起動する

Linux 6.12 と 6.18 の `x86_64_defconfig` で、カーネル本体、モジュール、ホスト側の C 製ツールを Haya でビルドできます。起動検査には、ディスクとネットワークを接続しない QEMU 仮想マシンを使います。ホストへのモジュール導入や、ブート設定の変更は行いません。

## 起動イメージを試す

`haya-linux-6.18-x86_64.tar.gz` を入手した場合は、Python 3、`sha256sum` と `qemu-system-x86_64` を使ってすぐに再検査できます。6.12 版ではファイル名の版番号を変更してください。

```sh
tar xzf haya-linux-6.18-x86_64.tar.gz
cd haya-linux-6.18-x86_64
./boot.sh
```

ファイルのチェックサムを検証した後、保存済みの引数で QEMU を起動します。`HAYA-SELF-OK` はコンパイラのバイト一致、`HAYA-BOOT-OK` はゲストの検査完了を示します。検査が終わると VM は自動停止します。

## 標準構成を一括検査する

実行ファイル同梱版を展開し、Haya のディレクトリで実行します。ソース版から始める場合は、最初の行を `make -j4 bootstrap` に変更します。

```sh
make CC=false self
make CC=false linux-smoke LINUX_SRC=/path/to/linux-6.18 LINUX_CONFIG=defconfig JOBS=4
```

1. `make CC=false self` が同梱の Haya からランタイム、組み込みリソース、コンパイラを再構築します。`PATH` を空にした再検査でも全出力が一致することを要求します。
2. `linux-smoke` が毎回新しい `build/linux-test.XXXXXXXX/` を作り、コンパイラと対応するゲスト用ソースを保存します。`make x86_64_defconfig` の結果には手を加えません。
3. `make bzImage modules` を実行し、Kbuild が記録したコンパイルコマンド、ELF の構成、未解決参照、ブートイメージ、モジュールのバージョンと参照先を検査します。6.12 は CRC、6.18 は4 KiB 境界まで埋めたセットアップ部と全ペイロードのバイト一致を確認します。
4. 仮想 CPU を2個、メモリを512 MiB にして `bzImage` を起動します。KASLR が有効で、両方の CPU が稼働したことをシリアルログから確認します。
5. 静的リンクした [PID 1](../tests/linux/init.c) がモジュールを検査し、Haya をソースから再構築して元のファイルと全バイトを比較します。再構築したコンパイラで素数計算を並列ビルドして実行します。成功または異常終了を検出したらホスト側から VM を停止します。

### 必要なもの

- Linux x86-64 で動く Haya と、対応する版のソースツリー
- 下表のいずれかの Linux ソース
- Bash、GNU make、GNU binutils、開発用ヘッダー、Perl、Python 3、flex、bison、m4、bc、libelf と OpenSSL の開発用ファイル、圧縮用ツール
- `qemu-system-x86_64` と対応するファームウェア。TCG で動くため KVM は不要です。

| 上流ソース | 検証した tar.xz の SHA-256 |
| --- | --- |
| [Linux 6.12](https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.tar.xz) | `b1a2562be56e42afb3f8489d4c2a7ac472ac23098f1ef1c1e40da601f54625eb` |
| [Linux 6.18](https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.18.tar.xz) | `9106a4605da9e31ff17659d958782b815f9591ab308d03b0ee21aad6c7dced4b` |

`LINUX_SRC` には、ソースディレクトリで設定・ビルドを行っていない展開直後のツリーを指定します。Kbuild の制約上、両プロジェクトのパスに空白を含めないでください。

### 構成の違い

| `LINUX_CONFIG` | 生成するもの | 起動検査 |
| --- | --- | --- |
| `defconfig` | 上流の `x86_64_defconfig` による `vmlinux`、`bzImage` とモジュール | `bzImage`、2 CPU、KASLR、32ビット互換、ゲスト内の `efivarfs.ko` ロードとアンロード |
| `tiny`（既定） | `tinyconfig` にシリアルコンソール、PVH、initramfs、ELF 実行を追加 | `bzImage` と PVH 経由の `vmlinux` を各1 CPU で起動。`IA32=1` で32ビット互換も追加 |

軽量構成の全変更は [configure](../tests/linux/configure) で確認できます。標準構成では PVH が無効なので、ELF の直接起動は軽量構成で検査します。

```sh
make linux-smoke LINUX_SRC=/path/to/linux-6.12 IA32=1
```

`JOBS` の既定値は4です。`QEMU=/path/to/qemu-system-x86_64`、`HAYA_AS=/path/to/as` でコマンドを変更できます。`HAYA_HOST=0` を指定した場合に限り、ホストツールには Kbuild の既定の C コンパイラ、または明示した `HOSTCC` を使います。

## 処理の分担と検証範囲

| 対象 | 使う処理系 |
| --- | --- |
| ターゲット C、セットアップ用16ビット C、展開用コード、vDSO | [haya-kbuild](../tools/haya-kbuild) 経由で Haya が前処理から命令選択、レジスタ割り当て、GNU アセンブリ出力まで処理 |
| カーネルの手書き `.S`、リンカースクリプト | Haya が `-E -x assembler-with-cpp` で前処理 |
| カーネルのアセンブル、再配置、最終リンク | Kbuild が GNU as、GNU ld、objcopy、objtool などを実行 |
| 設定・検査用のホストプログラム | 既定では [haya-host](../tools/haya-host) を `HOSTCC` に指定。Haya が C と実行ファイルのリンクを担当。Kbuild はアーカイブ作成や部分リンクに binutils を利用 |
| `/init`、ゲスト内のコンパイラとテストプログラム | Haya 内蔵の x86-64 機械語生成器、ELF リンカー、静的 C ランタイム |
| 32ビット互換テストの `/compat32` | Haya の i386 PIC 出力を GNU as と GNU ld で再配置不要の ELF32 PIE に変換 |

### 標準構成の検査記録

| Linux | C → オブジェクト | C → アセンブリ | 手書き `.S` → オブジェクト | モジュール | モジュールが参照する外部シンボル | ホスト C 入力 | ホスト実行ファイル |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 6.12 | 2,895 | 3 | 52 | 9 | 165 | 55 | 21 |
| 6.18 | 2,934 | 4 | 67 | 9 | 182 | 55 | 20 |

外部シンボルはモジュールをまたいで重複を除き、`Module.symvers` と照合します。件数は構成やツールのバージョンで変わります。

2つのドライバは、C のコンパイル失敗時に他のコンパイラを試す処理を持ちません。カーネルの GNU 拡張を選ぶため、[共通の設定](../tools/haya-linux.sh)が `KERNELVERSION` を読み、`__GNUC__` などの互換マクロに Linux 6.12 では 5.1.0、6.18 では 8.1.0 を設定します。そのため `.config` には `CONFIG_CC_IS_GCC=y` と記録されます。実際のコンパイラを示す `__HAYA__`、`CONFIG_CC_VERSION_TEXT`、`--version`、起動時の `Linux version` 行も確認できます。

既定で同じ動作をする指定や一部の GCC 固有の警告グループはドライバが列挙して受け入れます。未知のオプションはエラーにし、`cc-option` が未実装機能を有効と誤判定しないよう検査します。`-Werror`、`-Wno-pointer-sign`、`-Wframe-larger-than=2048` は Haya 自身が処理します。フレームの検査は関数の固定領域を対象とし、VLA や実行時サイズの `alloca` は含みません。

## 出力と再検査

| ファイル | 内容 |
| --- | --- |
| `.config`、`configure.log` | 実際の設定とその生成過程 |
| `timing.log` | 設定、ビルド、各イメージの起動検査ごとの実時間と CPU 時間（秒） |
| `build.log`、`commands.log`、`host-commands.log` | Kbuild 出力、ターゲットとホストのドライバに渡った引数 |
| `verify.log` | [生成物とコンパイラ記録の検査](../tests/linux/verify-build.py) の結果 |
| `arch/x86/boot/bzImage`、`vmlinux` | 起動イメージとリンク済みの非圧縮 ELF64 |
| `root.cpio` | 非圧縮 newc 形式の initramfs。シェルやパッケージ管理ツールは含みません |
| `boot.py`、`boot.args` | 起動検査プログラムと、実際に指定したオプション |
| `boot-bzImage.log`、軽量構成の `boot-vmlinux.log` | シリアルコンソールの生ログ |
| `SHA256SUMS` | コンパイラ、設定、カーネル、initramfs、起動検査に必要なファイルのハッシュ |

ビルド名・ホスト名と時刻は再現性のため `haya@linux` と `2024-11-18 00:00:00 UTC` に固定しています。

クリーンビルドの実時間は `timing.log` の `configure` と `build` の `real` の和です。`build` にはアセンブル、リンク、圧縮と、標準構成ではモジュールの生成も含みます。Haya 自身の事前ビルド、出力検査、initramfs の作成、仮想マシンの実行は別に扱います。`user` と `sys` は子プロセスの CPU 時間を含むため、並列実行では合計が `real` を上回ることがあります。

実行されたプログラムも調べる場合は、コンパイラを自己ビルドしてから次を実行します。トレースの記録で処理時間が増えるため、所要時間の測定とは別のビルドで実施してください。

```sh
strace -f -s 4096 -e trace=execve,execveat -o build/processes.strace \
  make CC=false linux-smoke LINUX_SRC=/path/to/linux-6.12 LINUX_CONFIG=defconfig
python3 tests/linux/audit.py build/processes.strace
```

[audit.py](../tests/linux/audit.py) はホスト側の実行要求を名前ごとに集計し、Haya と両ドライバ、GNU as と ld が登場することを確認します。GCC、Clang、cc、cc1 など既知のコンパイラ名への実行要求があれば、検索に失敗した場合も検査を中断します。任意の名前に変更したプログラムの識別は行いません。

再検査には出力ディレクトリを指定します。以下は標準構成の例です。

```sh
out=build/linux-test.XXXXXXXX
(cd "$out" && sha256sum -c SHA256SUMS)
python3 tests/linux/verify-build.py "$out" --bzimage --modules \
  --driver "$PWD/tools/haya-kbuild" --host-driver "$PWD/tools/haya-host"
python3 tests/linux/boot.py --self --ia32 --module --smp 2 --memory 512 \
  --kaslr --timeout 300 "$out/arch/x86/boot/bzImage" "$out/root.cpio"
```

```text
HAYA-INIT Linux 6.12.0 x86_64 pid=1
HAYA-MODULE-OK load unload efivarfs
HAYA-IA32-OK ELF32 vDSO getpid clock_gettime64
HAYA-SELF-OK identical compiler image
pi(100000) = 9592
HAYA-BOOT-OK uname fork pipe waitpid
```

[boot.py](../tests/linux/boot.py) は識別情報や検査結果の欠落に加え、カーネルパニック、oops、スタックトレース、スケジューラー異常、タイマー検証の失敗も拒否します。モジュールは起動引数で明示した場合だけ PID 1 がゲストの RAM 上で読み込み、すぐに取り外します。ファームウェア変数をマウントしません。

成功したビルドから冒頭の起動用アーカイブを作るには、元の Linux ソースがある状態で次を実行します。

```sh
python3 -B tools/linux_bundle.py "$out" build/haya-linux-6.18-x86_64.tar.gz
```

検査した `bzImage`、`root.cpio`、対応する Haya、設定、ログ、起動に必要なスクリプトとライセンス文書をまとめます。非圧縮の `vmlinux` は元の出力先に残ります。`SQLITE_DIR` を付けたビルドでは、起動用アーカイブの `root.cpio` に指定した SQLite ソースも含みます。

## ゲスト内で SQLite をコンパイルする

追加検査では [SQLite 3.55.0 の amalgamation](https://sqlite.org/2026/sqlite-amalgamation-3550000.zip) を展開したディレクトリを指定できます。SQLite のソースは Haya の配布物に含まれません。

```sh
make linux-smoke LINUX_SRC=/path/to/linux-6.12 LINUX_CONFIG=defconfig \
  SQLITE_DIR=/path/to/sqlite-amalgamation-3550000
```

`sqlite3.c` と `sqlite3.h` をゲストに入れ、メモリを1 GiB に増やします。自己再ビルドした Haya が、単一スレッド・拡張の動的読み込み無効で SQLite 本体と [検査プログラム](../examples/sqlite/main.c) を静的リンクします。1,000行の挿入、インデックス、ロールバック、集計、整合性を確認し、成功時に `HAYA-SQLITE-OK SQLite 3.55.0 rows=1000 sum=500500 integrity=ok` を出力します。再検査では `boot.py` に `--sqlite --memory 1024 --timeout 600` を指定してください。

検証対象はここに挙げた Linux 6.12 と 6.18 の構成と QEMU 上での短時間の動作です。任意のカーネル版、ディストリビューション全体の再構築、実機・長時間運用についての保証はありません。
