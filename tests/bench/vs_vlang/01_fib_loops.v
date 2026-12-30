fn fib(n int) int {
	if n <= 1 {
		return n
	}
	return fib(n - 1) + fib(n - 2)
}

fn main() {
	f := fib(35)
	mut acc := i64(0)
	for i := i64(0); i < 10000000; i++ {
		acc = (acc + (i ^ (i >> 3))) & 0x7FFFFFFF
	}
	if f != 9227465 {
		exit(1)
	}
	if acc == 0 {
		exit(2)
	}
}
