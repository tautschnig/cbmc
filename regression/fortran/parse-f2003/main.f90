module m
  implicit none
  type, abstract :: shape
    real :: x = 0.0
  contains
    procedure(area_if), deferred, pass(self) :: area
    procedure :: show => show_shape
    generic :: print => show
  end type shape
  type, extends(shape) :: circle
    real, allocatable :: r(:)
    procedure(area_if), pointer, nopass :: f => null()
  end type circle
  type pt(k, n)
    integer, kind :: k = 4
    integer, len :: n
    real(k) :: v(n)
  end type
  enum, bind(c)
    enumerator :: red = 1, green
  end enum
  abstract interface
    real function area_if(self)
      import :: shape
      class(shape), intent(in) :: self
    end function
  end interface
contains
  subroutine show_shape(self)
    class(shape), intent(in) :: self
    type(pt(8, :)), allocatable :: p
    integer :: i, a(10)
    select type (s => self)
    type is (circle)
      print *, s%r
    class is (shape)
      print *, s%x
    class default
      continue
    end select
    where (a > 0)
      a = 1
    elsewhere (a < 0)
      a = -1
    elsewhere
      a = 0
    end where
    where (a > 5) a = 5
    forall (i = 1:10:2, a(i) > 0) a(i) = 0
    do concurrent (i = 1:10) local(p) shared(a)
      a(i) = i
    end do
    blk: block
      integer :: t
      t = 1
    end block blk
    associate (z => a(1) + 1)
      print *, z
    end associate
  end subroutine
end module m
