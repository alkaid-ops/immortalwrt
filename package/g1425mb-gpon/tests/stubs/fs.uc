// Host test stub of ucode's fs module: every absolute path the plugin
// reads is looked up under $GPON_TEST_ROOT. The real module is loaded as
// "realfs" (a link to fs.so that tests/run.sh puts on the search path).
let real = require('realfs');
let root = getenv('GPON_TEST_ROOT');

function at(p) {
	return substr(p, 0, 1) == '/' ? root + p : p;
}

export function readfile(p, n) {
	return real.readfile(at(p), n);
}

export function access(p, m) {
	return real.access(at(p), m);
}

export function glob(...pats) {
	let out = [];

	for (let p in real.glob(...map(pats, at)) ?? [])
		push(out, index(p, root) == 0 ? substr(p, length(root)) : p);

	return out;
}
