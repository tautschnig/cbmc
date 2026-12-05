.class public lvt_mismatch
.super java/lang/Object

.method public <init>()V
  aload_0
  invokenonvirtual java/lang/Object/<init>()V
  return
.end method

; The local variable table says that slot 1 holds a String s and slot 2 a
; long n, but the code stores and loads an int in both slots (kotlinc emits
; such ranges for inlined functions). The table is debug information; the
; instructions decide the type of a local.
.method public static f(I)I
  .limit stack 2
  .limit locals 4
  .var 0 is x I from Label0 to Label3
  .var 1 is s Ljava/lang/String; from Label1 to Label3
  .var 2 is n J from Label2 to Label3

Label0:
  ; s = x + 1
  iload_0
  iconst_1
  iadd
  istore_1
Label1:
  ; n = s + 1
  iload_1
  iconst_1
  iadd
  istore_2
Label2:
  ; return n
  iload_2
  ireturn
Label3:
.end method
