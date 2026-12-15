// SPDX-License-Identifier: GPL-2.0-only
/* ME instances: storage, attribute access, table attributes, MIB upload. */
#include <stdlib.h>
#include <string.h>
#include "omci.h"

static void *xcalloc(size_t n, size_t s)
{
	void *p = calloc(n ? n : 1, s ? s : 1);

	if (!p) {
		logmsg(3, "out of memory");
		abort();
	}
	return p;
}

unsigned attr_off(const struct me_class *c, unsigned idx)
{
	unsigned off = 0;

	for (unsigned i = 0; i < idx && i < c->nattr; i++)
		if (!(c->a[i].flags & A_TABLE))
			off += c->a[i].size;
	return off;
}

static unsigned values_len(const struct me_class *c)
{
	return c ? attr_off(c, c->nattr) : 0;
}

struct me *me_find(struct omci_ctx *ctx, uint16_t cls, uint16_t id)
{
	for (struct me *m = ctx->head; m; m = m->next)
		if (m->cls == cls && m->id == id)
			return m;
	return NULL;
}

struct me *me_new(struct omci_ctx *ctx, uint16_t cls, uint16_t id)
{
	struct me *m = xcalloc(1, sizeof(*m));

	m->cls = cls;
	m->id = id;
	m->c = me_class_find(cls);
	m->v = xcalloc(values_len(m->c) + 1, 1);
	if (ctx->tail)
		ctx->tail->next = m;
	else
		ctx->head = m;
	ctx->tail = m;
	return m;
}

static void me_free(struct me *m)
{
	for (unsigned i = 0; i < OMCI_MAX_ATTR; i++)
		free(m->t[i].d);
	free(m->blob);
	free(m->v);
	free(m);
}

void me_delete(struct omci_ctx *ctx, struct me *me)
{
	struct me *prev = NULL;

	for (struct me *m = ctx->head; m; prev = m, m = m->next) {
		if (m != me)
			continue;
		if (prev)
			prev->next = m->next;
		else
			ctx->head = m->next;
		if (ctx->tail == m)
			ctx->tail = prev;
		me_free(m);
		return;
	}
}

void mib_clear(struct omci_ctx *ctx)
{
	struct me *m = ctx->head;

	while (m) {
		struct me *n = m->next;

		me_free(m);
		m = n;
	}
	ctx->head = ctx->tail = NULL;
}

bool me_attr_is_table(const struct me *me, unsigned idx)
{
	return me->c && idx < me->c->nattr && (me->c->a[idx].flags & A_TABLE);
}

unsigned me_attr_size(const struct me *me, unsigned idx)
{
	return (me->c && idx < me->c->nattr) ? me->c->a[idx].size : 0;
}

uint8_t *me_attr(struct me *me, unsigned idx)
{
	if (!me->c || idx >= me->c->nattr || me_attr_is_table(me, idx))
		return NULL;
	return me->v + attr_off(me->c, idx);
}

void me_set(struct me *me, unsigned idx, const void *src, size_t len)
{
	uint8_t *p = me_attr(me, idx);
	unsigned sz = me_attr_size(me, idx);

	if (!p)
		return;
	memset(p, 0, sz);
	memcpy(p, src, len < sz ? len : sz);
}

void me_set_uint(struct me *me, unsigned idx, uint64_t v)
{
	uint8_t *p = me_attr(me, idx);
	unsigned sz = me_attr_size(me, idx);

	if (!p)
		return;
	for (unsigned i = 0; i < sz; i++)
		p[sz - 1 - i] = i < 8 ? (uint8_t)(v >> (8 * i)) : 0;
}

uint64_t me_uint(struct me *me, unsigned idx)
{
	uint8_t *p = me_attr(me, idx);
	unsigned sz = me_attr_size(me, idx);
	uint64_t v = 0;

	if (!p || sz > 8)
		return 0;
	for (unsigned i = 0; i < sz; i++)
		v = v << 8 | p[i];
	return v;
}

void me_set_str(struct me *me, unsigned idx, const char *s)
{
	me_set(me, idx, s, strlen(s));
}

void me_fill(struct me *me, unsigned idx, uint8_t byte)
{
	uint8_t *p = me_attr(me, idx);

	if (p)
		memset(p, byte, me_attr_size(me, idx));
}

struct blob *me_blob(struct me *me, uint16_t mask, bool create)
{
	for (unsigned i = 0; i < me->nblob; i++)
		if (me->blob[i].mask == mask)
			return &me->blob[i];
	if (!create || me->nblob >= 32)
		return NULL;
	struct blob *b = realloc(me->blob, (me->nblob + 1) * sizeof(*b));

	if (!b)
		return NULL;
	me->blob = b;
	memset(&b[me->nblob], 0, sizeof(*b));
	b[me->nblob].mask = mask;
	return &b[me->nblob++];
}

/* ------------------------------------------------------------ tables */

void me_table_append(struct me *me, unsigned idx, const uint8_t *entry)
{
	unsigned sz = me_attr_size(me, idx);
	struct me_table *t = &me->t[idx];
	uint8_t *d = realloc(t->d, (t->n + 1) * sz);

	if (!d)
		return;
	t->d = d;
	memcpy(d + t->n * sz, entry, sz);
	t->n++;
}

static void table_remove(struct me_table *t, size_t i, unsigned sz)
{
	memmove(t->d + i * sz, t->d + (i + 1) * sz, (t->n - i - 1) * sz);
	t->n--;
}

static bool all_ff(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != 0xff)
			return false;
	return true;
}

static bool all_zero(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i])
			return false;
	return true;
}

/*
 * One table entry from a Set. Keys and delete rules per class (G.988):
 *  171 attr 6  key = first 8 bytes (filter); last 8 bytes all 0xff deletes
 *  281 attr 9  key = GEM port + secondary key; IP range 0.0.0.0 deletes
 *  309 attr 7/8 key = 2-byte row key (bits 13..0); bits 15..14 = 10 delete,
 *               11 clear the table
 *  others      appended; an identical entry replaces itself
 */
int me_table_set(struct me *me, unsigned idx, const uint8_t *e)
{
	unsigned sz = me_attr_size(me, idx);
	struct me_table *t = &me->t[idx];
	unsigned key = sz;
	bool del = false;

	if (me->cls == 171 && idx == 5) {
		key = 8;
		del = all_ff(e + 8, 8);
	} else if (me->cls == 281 && idx == 8) {
		key = 4;
		del = all_zero(e + 4, 8);
	} else if (me->cls == 309 && (idx == 6 || idx == 7)) {
		unsigned op = e[0] >> 6;

		if (op == 3) {
			free(t->d);
			t->d = NULL;
			t->n = 0;
			return 0;
		}
		for (size_t i = 0; i < t->n; i++) {
			uint8_t *x = t->d + i * sz;

			if (((x[0] & 0x3f) << 8 | x[1]) == ((e[0] & 0x3f) << 8 | e[1])) {
				if (op == 2)
					table_remove(t, i, sz);
				else
					memcpy(x, e, sz);
				return 0;
			}
		}
		if (op != 2)
			me_table_append(me, idx, e);
		return 0;
	} else if (me->cls == 0xff19 && idx == 1) {
		key = 2;
	}

	for (size_t i = 0; i < t->n; i++) {
		uint8_t *x = t->d + i * sz;

		if (memcmp(x, e, key))
			continue;
		if (del)
			table_remove(t, i, sz);
		else
			memcpy(x, e, sz);
		return 0;
	}
	if (!del)
		me_table_append(me, idx, e);
	return 0;
}

size_t me_table_bytes(struct me *me, unsigned idx, uint8_t **out)
{
	unsigned sz = me_attr_size(me, idx);

	*out = me->t[idx].d;
	return me->t[idx].n * sz;
}

/* the three rules every Extended VLAN ME starts with (G.988 9.3.13):
 * untagged, single-tagged and double-tagged frames pass unchanged */
static const uint8_t ext_vlan_default[3][16] = {
	{ 0xf8, 0, 0, 0, 0xf8, 0, 0, 0, 0, 0x0f, 0, 0, 0, 0x0f, 0, 0 },
	{ 0xf8, 0, 0, 0, 0xe8, 0, 0, 0, 0, 0x0f, 0, 0, 0, 0x0f, 0, 0 },
	{ 0xe8, 0, 0, 0, 0xe8, 0, 0, 0, 0, 0x0f, 0, 0, 0, 0x0f, 0, 0 },
};

void me_ext_vlan_defaults(struct me *me)
{
	for (int i = 0; i < 3; i++)
		me_table_append(me, 5, ext_vlan_default[i]);
}

bool ext_vlan_is_default(const uint8_t *rule)
{
	for (int i = 0; i < 3; i++)
		if (!memcmp(rule, ext_vlan_default[i], 8))
			return true;
	return false;
}

/* ------------------------------------------------------------ upload */

static void upl_add(struct omci_ctx *ctx, unsigned *cap, struct me *m, uint16_t mask)
{
	if (ctx->nupl == *cap) {
		*cap = *cap ? *cap * 2 : 1024;
		ctx->upl = realloc(ctx->upl, *cap * sizeof(*ctx->upl));
		if (!ctx->upl) {
			logmsg(3, "out of memory");
			abort();
		}
	}
	struct upload_entry *u = &ctx->upl[ctx->nupl++];
	unsigned n = 0;

	memset(u, 0, sizeof(*u));
	u->cls = m->cls;
	u->id = m->id;
	u->mask = mask;
	for (unsigned i = 0; m->c && i < m->c->nattr; i++) {
		if (!(mask & (0x8000 >> i)) || me_attr_is_table(m, i))
			continue;
		unsigned sz = me_attr_size(m, i);

		if (n + sz > UPLOAD_SPACE)
			break;
		memcpy(u->v + n, me_attr(m, i), sz);
		n += sz;
	}
}

/* snapshot of the MIB as upload-next messages; returns their number */
unsigned mib_upload_build(struct omci_ctx *ctx)
{
	unsigned cap = 0;

	free(ctx->upl);
	ctx->upl = NULL;
	ctx->nupl = 0;

	for (struct me *m = ctx->head; m; m = m->next) {
		const struct me_class *c = m->c;

		if (!c || (c->flags & C_NOUPLOAD))
			continue;
		if (c->nup) {
			for (unsigned k = 0; k < c->nup; k++)
				upl_add(ctx, &cap, m, c->up[k]);
			continue;
		}
		/* first-fit: uploadable, non-table attributes in order */
		uint16_t mask = 0;
		unsigned n = 0;

		for (unsigned i = 0; i < c->nattr; i++) {
			unsigned sz = c->a[i].size;

			if (c->a[i].flags & (A_TABLE | A_NOUP))
				continue;
			if (n + sz > UPLOAD_SPACE && mask) {
				upl_add(ctx, &cap, m, mask);
				mask = 0;
				n = 0;
			}
			mask |= 0x8000 >> i;
			n += sz;
		}
		if (mask || c->nattr == 0)
			upl_add(ctx, &cap, m, mask);
	}
	return ctx->nupl;
}
