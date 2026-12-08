; p.J extends p.I and declares value() with default access, overriding the
; public I.value(). javac rejects this (weaker access); the JVM accepts it.

.class public p/J
.super p/I

.method public <init>()V
  .limit stack 1
  .limit locals 1
  aload_0
  invokespecial p/I/<init>()V
  return
.end method

.method value()I
  .limit stack 1
  .limit locals 1
  iconst_3
  ireturn
.end method

.method public callValueInJ()I
  .limit stack 1
  .limit locals 1
  aload_0
  invokevirtual p/J/value()I
  ireturn
.end method
