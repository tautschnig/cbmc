; A method whose local variable table describes its parameter in two
; ranges, neither starting at address 0, as kotlinc emits for the
; parameters of suspend functions (the coroutine state machine splits
; their live ranges): f(x) = x + 2
.class public lvt_param_ranges
.super java/lang/Object

.method public static f(I)I
  .limit stack 2
  .limit locals 2
  .var 0 is x I from Label1 to Label2
  .var 0 is x I from Label3 to Label4
  iconst_1
  istore_1
Label1:
  iload_0
  iload_1
  iadd
  istore_0
Label2:
  iinc 1 0
Label3:
  iload_0
  iload_1
  iadd
Label4:
  ireturn
.end method
