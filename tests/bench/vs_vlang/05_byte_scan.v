fn main() {
	mut buf := []u8{len: 65536}
	for i := 0; i < 65536; i++ {
		m := i % 16
		if m == 0 {
			buf[i] = 44
		} else if m == 7 {
			buf[i] = 58
		} else if m == 15 {
			buf[i] = 10
		} else {
			buf[i] = u8(97 + (i % 26))
		}
	}
	mut hits := i64(0)
	for rep := 0; rep < 1000; rep++ {
		for i := 0; i < 65536; i++ {
			b := buf[i]
			if b == 44 || b == 58 || b == 10 {
				hits++
			}
		}
	}
	if hits != 12288000 {
		exit(1)
	}
}
