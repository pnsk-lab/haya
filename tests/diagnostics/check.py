"""Every rejected translation unit must fail normally at the relevant source line."""
import os
import re
import subprocess
import sys


# Each unit starts after a blank line to catch diagnostics fixed at line one.
# Match only a useful fragment, allowing the surrounding detail to improve.
REJECT = [
    # Preprocessing, tokenization, literal conversion.
    ("duplicate macro parameter", "#define M(a,a) a"),
    ("whitespace after macro name", "#define M-1"),
    ("variadic argument", "#define V(x,...) x\nint v=V(2);", 3),
    ("macro parameter", "#define M(a) #b"),
    ("replacement list", "#define M(a) a ##"),
    ("expects 2 arguments", "#define M(a,b) a+b\nint v=M(1);", 3),
    ("division by zero", "#if 2 / 0\n#endif"),
    ("without matching", "#endif"),
    ("unterminated #if", "#if 1\nint v;"),
    ("not found", "#include <haya_missing_542.h>"),
    ("stop here", "#error stop here"),
    ("unterminated block comment", "int v; /*"),
    ("invalid preprocessing token", "int x=@;"),
    ("invalid digit", "int x=08;"),
    ("suffix", "int x=42uu;"),
    ("exponent", "double x=0x1.2;"),
    ("empty character", "int x='';"),
    ("hexadecimal digit", r'char *p="\x";'),
    # Names, declaration compatibility, type formation, layout.
    ("keyword", "int while;"),
    ("empty declaration", "int;"),
    ("empty declaration", "void f(void){ int; }"),
    ("empty declaration", "typedef int;"),
    ("redeclaration", "typedef int I[]; typedef int I[2];"),
    ("conflicting types", "int f(int); int f(){return 0;}"),
    ("conflicting types", "int f(){return 0;} int f(int);"),
    # Visible declarations contribute to a composite type. An extern
    # declaration in a different function does not change the visible bound.
    ("too many", "int f(void); int f(){return 0;} int g(void){return f(1);}"),
    ("too few", "int f(int); int f(x) int x; {return x;} int g(void){return f();}"),
    ("incomplete", "void f(void){extern int a[3];} int g(void){extern int a[];return sizeof a;}"),
    ("incompatible pointer", "int (*f(void))[3]; int (*f(void))[]{return (int (*)[4])0;}"),
    ("incomplete", "int sum(int (*p)[4]); int sum(int (*p)[]) {return sizeof *p;}"),
    ("undeclared", "int f(void){ { int x=1; } return x; }"),
    ("redeclaration", "int f(int x){ int x; return 0; }"),
    ("conflicting types", "int f(int); int f(double);"),
    ("redefinition", "void f(void){} void f(void){}"),
    ("storage class", "static extern int x;"),
    ("cannot return", "int f(void)[3];"),
    ("negative", "int a[-1];"),
    ("array", "int a[0];"),
    ("array bound", "int a[1.5];"),
    ("variably modified", "extern int n; int a[n];"),
    ("incomplete", "void f(void){ struct S x; }"),
    ("duplicate member", "struct S { int a; union { int a; }; };"),
    ("bit-field width", "struct S { unsigned x:33; };"),
    ("flexible array", "struct S { int a[]; int b; };"),
    ("flexible", "struct S { int n; int a[]; }; struct S s[2];"),
    ("flexible", "struct S { int n; int a[]; }; struct T { struct S s; };"),
    ("alignment", "_Alignas(3) int x;"),
    ("alignment", "_Alignas(1) int x;"),
    ("static assertion failed", '_Static_assert(0, "layout");'),
    ("integer constant", '_Static_assert(1 + (int)+0.1, "x");'),
    ("integer constant", '_Static_assert(1 + (int)(double)0.1, "x");'),
    ("duplicate type", "int x=_Generic(1, int:0, signed int:1);"),
    ("no generic association", "int x=_Generic(1, float:0);"),
    # Initializers, assignments, expressions, calls.
    ("expected expression", "int x=1+;"),
    ("too long", 'char name[2]="abc";'),
    ("array bounds", "int a[2]={[2]=1};"),
    ("excess element", "int a[1]={1,2};"),
    ("no member", "struct S { int x; } s={.y=0};"),
    ("constant", "int f(void); int x=f();"),
    ("initializer", "void f(int n){ int a[n]={1}; }"),
    ("read-only", "void f(const int *p){ *p=1; }"),
    ("register", "void f(void){ register int x; int *p=&x; }"),
    ("register", "void f(register int x){ int *p=&x; }"),
    ("register", "void f(void){ register struct S{int i;} s; int *p=&s.i; }"),
    ("register", "int f(void){ register int a[1]={1}; return a[0]; }"),
    ("modifiable lvalue", "void f(int x){ (x+1)=2; }"),
    ("assign to an array", "void f(void){ int a[1], b[1]; a=b; }"),
    ("discards qualifiers", "void f(const int *p){ int *q=p; }"),
    ("discards qualifiers", "void f(const unsigned *p){ int *q=p; }"),
    ("differ in signedness", "void f(unsigned *p){ int *q=p; }"),
    ("pointer", "void f(int *p){ p+=1.5; }"),
    ("two integers", "int f(void){ return 1.5%1; }"),
    ("bit-field", "struct S { int a:4; }; void f(struct S s){ &s.a; }"),
    ("not a function", "void f(int n){ n(); }"),
    ("too few", "int f(int); int g(void){return f();}"),
    ("too many", "void f(void); void g(void){f(1);}"),
    # Control flow and scopes of variably modified identifiers.
    ("return without", "int f(void){return;}"),
    ("return with", "void f(void){return 1;}"),
    ("outside a loop", "void f(void){break;}"),
    ("outside a loop", "void f(void){switch(1){case 1: continue;}}"),
    ("outside a switch", "void f(void){case 1: return;}"),
    ("duplicate default", "void f(int x){switch(x){default:; default:;}}"),
    ("duplicate", "void f(unsigned x){switch(x){case -1:; case ~0u:;}}"),
    ("undefined label", "void f(void){goto absent;}"),
    ("duplicate label", "void f(void){L:; {L:;}}"),
    ("jump into", "void f(int n){goto L; int a[n]; L:;}"),
    ("jumps into", "void f(int n){switch(n){typedef int A[n]; case 2:;}}"),
    ("expected '}'", "void f(void){\n  int x;", 4),
    ("undeclared", '#line 70 "logical.c"\nint v=missing;', 70, "logical.c"),
]

ACCEPT = [
    "#if 0 && 1 / 0\n#error dead path\n#endif\nint x;",
    "#define M(a,b) a ## b\nint M(part,);",
    "#define V(x,...) x\nint v=V(2,);",
    "#define V(...) 1\nint v=V();",
    "typedef int I; typedef signed int I; I value;",
    "void f(register int *p){ int *q=&p[0]; int *r=&*p; }",
    "int f(void){ register int a[2]; return sizeof a; }",
    "struct S { int n; int a[]; }; union U { struct S s; };",
    "int f(void); int f(){return 0;} int f(void);",
    'extern int (*a)[]; extern int (*a)[3]; _Static_assert(sizeof *a==3*sizeof(int),"bound");',
    "int a[4]; int f(void){extern int a[]; return sizeof a;}",
    'enum { VALUE = (int)(2.5) }; _Static_assert(VALUE == 2, "x");',
    "struct S; struct S *p; struct S { const struct S *next; int data[]; };",
    "int f(int); int f(); int f(int x){ { int x=1; } return x; }",
    "void f(int a[*]); void f(int a[static 2]){ a[1]=0; }",
    'char word[3]="abc"; int a[]={[4]=2, [1]=3};',
    "void f(int n){ int a[n]; goto L; L: a[0]=1; }",
    "int f(int x){ _Generic(x,int:x,default:0)=3; return x; }",
    'enum { A = 1 ? 5 : 1/0 }; _Static_assert(A==5, "constant");',
]

command = [os.environ.get("HAYA", "./haya"), "-std=c11", "-Werror", "-fsyntax-only", "-"]


def check(source, fragment=None, line=2, name="<stdin>"):
    run = subprocess.run(command, input="\n" + source + "\n",
                         text=True, capture_output=True, timeout=5)
    if fragment is None:
        ok = run.returncode == 0 and not run.stderr
    else:
        header = rf"^{re.escape(name)}:{line}:([1-9][0-9]*): error: .*{re.escape(fragment)}"
        found = re.match(header, run.stderr, re.I)
        lines = run.stderr.splitlines()
        # These short ASCII examples have a four-space source gutter.
        ok = (0 < run.returncode < 126 and found and len(lines) >= 3
              and lines[2].find("^") == 4 + int(found[1]) - 1)
    if not ok or run.stdout:
        want = f"{name}:{line}: {fragment}" if fragment else "successful compilation"
        print(f"FAILED {source!r} (exit {run.returncode}), expected {want}", file=sys.stderr)
        print(run.stderr or run.stdout, file=sys.stderr)
        return 1
    return 0


failures = sum(check(src, msg, *loc) for msg, src, *loc in REJECT)
failures += sum(check(src) for src in ACCEPT)
if failures:
    sys.exit(f"C11 diagnostics  {failures} failed")
print(f"C11 diagnostics  {len(REJECT)} rejections and {len(ACCEPT)} valid controls passed")
