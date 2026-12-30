import json

struct Meta {
	port int
	name string
}

struct Doc {
	meta Meta
	port int
	ok   bool
	flag bool
}

fn main() {
	raw := '{"meta":{"port":9999,"name":"cz"},"arr":[{"port":8888}],"port":4545,"ok":true,"flag":false}'
	mut sum := i64(0)
	for i := 0; i < 50000; i++ {
		d := json.decode(Doc, raw) or { exit(2) }
		sum += d.port
		if d.ok {
			sum += 1
		}
		if !d.flag {
			sum += 2
		}
	}
	if sum != 227400000 {
		exit(1)
	}
}
