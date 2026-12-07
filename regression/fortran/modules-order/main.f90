! main.f90 is listed first and its name sorts first, but it uses module
! stack from stack.f90, which is therefore typechecked first
program main
  use stack
  call push(1)
end program main
