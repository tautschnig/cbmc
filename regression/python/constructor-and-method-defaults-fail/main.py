class A:
    def __init__(self, a, b=2):
        self.x = a + b


assert A(1).x != 3
