/* Portable P-256 (NIST secp256r1) for LE Secure Connections fallback. */
#include "btd_p256.h"
#include <string.h>

typedef struct { uint32_t v[8]; } fe_t;

static const fe_t P = {{0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0, 0,
        1u, 0xFFFFFFFFu}};
static const fe_t P_MINUS_2 = {{0xFFFFFFFDu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0, 0,
        1u, 0xFFFFFFFFu}};
static const fe_t C = {{1u, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
        0xFFFFFFFEu, 0}};
static const fe_t N = {{0xFC632551u, 0xF3B9CAC2u, 0xA7179E84u, 0xBCE6FAADu,
        0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0xFFFFFFFFu}};
static const fe_t B_COEF = {{0x27D2604Bu, 0x3BCE3C3Eu, 0xCC53B0F6u, 0x651D06B0u,
        0x769886BCu, 0xB3EBBD55u, 0xAA3A93E7u, 0x5AC635D8u}};
static const fe_t GX = {{0xD898C296u, 0xF4A13945u, 0x2DEB33A0u, 0x77037D81u,
        0x63A440F2u, 0xF8BCE6E5u, 0xE12C4247u, 0x6B17D1F2u}};
static const fe_t GY = {{0x37BF51F5u, 0xCBB64068u, 0x6B315ECEu, 0x2BCE3357u,
        0x7C0F9E16u, 0x8EE7EB4Au, 0xFE1A7F9Bu, 0x4FE342E2u}};

static void fe_clear(fe_t* r) {
    memset(r, 0, sizeof(*r));
}

static int fe_is_zero(const fe_t* a) {
    uint32_t x = 0;
    for(int i = 0; i < 8; i++)
        x |= a->v[i];
    return x == 0;
}

static int fe_cmp(const fe_t* a, const fe_t* b) {
    for(int i = 7; i >= 0; i--) {
        if(a->v[i] < b->v[i])
            return -1;
        if(a->v[i] > b->v[i])
            return 1;
    }
    return 0;
}

static uint32_t fe_sub_raw(fe_t* r, const fe_t* a, const fe_t* b) {
    uint64_t borrow = 0;
    for(int i = 0; i < 8; i++) {
        uint64_t t = (uint64_t)a->v[i] - (uint64_t)b->v[i] - borrow;
        r->v[i] = (uint32_t)t;
        borrow = (t >> 32) != 0;
    }
    return (uint32_t)borrow;
}

static void fe_add_raw(fe_t* r, const fe_t* a, const fe_t* b) {
    uint64_t carry = 0;
    for(int i = 0; i < 8; i++) {
        uint64_t t = (uint64_t)a->v[i] + (uint64_t)b->v[i] + carry;
        r->v[i] = (uint32_t)t;
        carry = t >> 32;
    }
}

static void fe_add(fe_t* r, const fe_t* a, const fe_t* b) {
    fe_t t;
    uint64_t carry = 0;
    for(int i = 0; i < 8; i++) {
        uint64_t s = (uint64_t)a->v[i] + (uint64_t)b->v[i] + carry;
        t.v[i] = (uint32_t)s;
        carry = s >> 32;
    }
    if(carry)
        fe_add_raw(&t, &t, &C);
    else if(fe_cmp(&t, &P) >= 0)
        fe_sub_raw(&t, &t, &P);
    *r = t;
}

static void fe_sub(fe_t* r, const fe_t* a, const fe_t* b) {
    fe_t t;
    uint32_t borrow = fe_sub_raw(&t, a, b);
    if(borrow)
        fe_add_raw(&t, &t, &P);
    *r = t;
}

static void fe_mul(fe_t* r, const fe_t* a, const fe_t* b) {
    uint32_t prod[16];
    fe_t rem;
    memset(prod, 0, sizeof(prod));
    for(int i = 0; i < 8; i++) {
        uint64_t carry = 0;
        for(int j = 0; j < 8; j++) {
            uint64_t cur = (uint64_t)prod[i + j] +
                    (uint64_t)a->v[i] * (uint64_t)b->v[j] + carry;
            prod[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        int k = i + 8;
        while(carry != 0 && k < 16) {
            uint64_t cur = (uint64_t)prod[k] + (uint32_t)carry;
            prod[k] = (uint32_t)cur;
            carry = cur >> 32;
            k++;
        }
    }
    fe_clear(&rem);
    for(int i = 15; i >= 0; i--) {
        for(int bit = 31; bit >= 0; bit--) {
            uint32_t carry = (prod[i] >> bit) & 1u;
            for(int k = 0; k < 8; k++) {
                uint32_t nc = rem.v[k] >> 31;
                rem.v[k] = (rem.v[k] << 1) | carry;
                carry = nc;
            }
            if(carry)
                fe_add_raw(&rem, &rem, &C);
            else if(fe_cmp(&rem, &P) >= 0)
                fe_sub_raw(&rem, &rem, &P);
        }
    }
    *r = rem;
}

static void fe_inv(fe_t* r, const fe_t* a) {
    fe_t res, base;
    fe_clear(&res);
    res.v[0] = 1;
    base = *a;
    for(int bit = 0; bit < 256; bit++) {
        if((P_MINUS_2.v[bit >> 5] >> (bit & 31)) & 1u)
            fe_mul(&res, &res, &base);
        fe_mul(&base, &base, &base);
    }
    *r = res;
}

static int fe_from_le(fe_t* r, const uint8_t b[32]) {
    for(int i = 0; i < 8; i++) {
        r->v[i] = (uint32_t)b[i * 4] |
                ((uint32_t)b[i * 4 + 1] << 8) |
                ((uint32_t)b[i * 4 + 2] << 16) |
                ((uint32_t)b[i * 4 + 3] << 24);
    }
    return fe_cmp(r, &P) < 0;
}

static void fe_to_le(uint8_t b[32], const fe_t* a) {
    for(int i = 0; i < 8; i++) {
        b[i * 4] = (uint8_t)a->v[i];
        b[i * 4 + 1] = (uint8_t)(a->v[i] >> 8);
        b[i * 4 + 2] = (uint8_t)(a->v[i] >> 16);
        b[i * 4 + 3] = (uint8_t)(a->v[i] >> 24);
    }
}

typedef struct {
    fe_t x, y, z;
    int inf;
} jac_t;

static void jac_double(jac_t* r, const jac_t* p) {
    fe_t delta, gamma, beta, alpha, t, t2, x3, y3, z3;
    fe_t b2, b4, b8, g2;
    if(p->inf || fe_is_zero(&p->y)) {
        r->inf = 1;
        return;
    }
    fe_mul(&delta, &p->z, &p->z);
    fe_mul(&gamma, &p->y, &p->y);
    fe_mul(&beta, &p->x, &gamma);
    fe_sub(&t, &p->x, &delta);
    fe_add(&t2, &p->x, &delta);
    fe_mul(&alpha, &t, &t2);
    fe_add(&t, &alpha, &alpha);
    fe_add(&alpha, &t, &alpha);
    fe_add(&b2, &beta, &beta);
    fe_add(&b4, &b2, &b2);
    fe_add(&b8, &b4, &b4);
    fe_mul(&t, &alpha, &alpha);
    fe_sub(&x3, &t, &b8);
    fe_add(&t, &p->y, &p->z);
    fe_mul(&z3, &t, &t);
    fe_sub(&z3, &z3, &gamma);
    fe_sub(&z3, &z3, &delta);
    fe_mul(&g2, &gamma, &gamma);
    fe_add(&t, &g2, &g2);
    fe_add(&t, &t, &t);
    fe_add(&t, &t, &t);
    fe_sub(&t2, &b4, &x3);
    fe_mul(&y3, &alpha, &t2);
    fe_sub(&y3, &y3, &t);
    r->x = x3;
    r->y = y3;
    r->z = z3;
    r->inf = 0;
}

static void jac_add(jac_t* r, const jac_t* a, const jac_t* b) {
    fe_t z1z1, z2z2, u1, u2, s1, s2, h, rr, h2, h3, v, x3, y3, z3, t;
    if(a->inf) {
        *r = *b;
        return;
    }
    if(b->inf) {
        *r = *a;
        return;
    }
    fe_mul(&z1z1, &a->z, &a->z);
    fe_mul(&z2z2, &b->z, &b->z);
    fe_mul(&u1, &a->x, &z2z2);
    fe_mul(&u2, &b->x, &z1z1);
    fe_mul(&t, &b->z, &z2z2);
    fe_mul(&s1, &a->y, &t);
    fe_mul(&t, &a->z, &z1z1);
    fe_mul(&s2, &b->y, &t);
    fe_sub(&h, &u2, &u1);
    fe_sub(&rr, &s2, &s1);
    if(fe_is_zero(&h)) {
        if(fe_is_zero(&rr)) {
            jac_double(r, a);
        }
        else {
            r->inf = 1;
        }
        return;
    }
    fe_mul(&h2, &h, &h);
    fe_mul(&h3, &h, &h2);
    fe_mul(&v, &u1, &h2);
    fe_mul(&t, &rr, &rr);
    fe_sub(&x3, &t, &h3);
    fe_add(&t, &v, &v);
    fe_sub(&x3, &x3, &t);
    fe_sub(&t, &v, &x3);
    fe_mul(&y3, &rr, &t);
    fe_mul(&t, &s1, &h3);
    fe_sub(&y3, &y3, &t);
    fe_mul(&z3, &a->z, &b->z);
    fe_mul(&z3, &z3, &h);
    r->x = x3;
    r->y = y3;
    r->z = z3;
    r->inf = 0;
}

static int point_on_curve(const fe_t* x, const fe_t* y) {
    fe_t lhs, rhs, t;
    if(fe_cmp(x, &P) >= 0 || fe_cmp(y, &P) >= 0)
        return 0;
    fe_mul(&lhs, y, y);
    fe_mul(&rhs, x, x);
    fe_mul(&rhs, &rhs, x);
    fe_add(&t, x, x);
    fe_add(&t, &t, x);
    fe_sub(&rhs, &rhs, &t);
    fe_add(&rhs, &rhs, &B_COEF);
    return fe_cmp(&lhs, &rhs) == 0;
}

static int scalar_mul(const uint8_t priv[32], const jac_t* base_affine,
        fe_t* out_x, fe_t* out_y) {
    jac_t r, q, t;
    fe_t zinv, zinv2, zinv3;
    r.inf = 1;
    q = *base_affine;
    for(int bit = 0; bit < 256; bit++) {
        if((priv[bit >> 3] >> (bit & 7)) & 1u) {
            jac_add(&t, &r, &q);
            r = t;
        }
        jac_double(&t, &q);
        q = t;
    }
    if(r.inf || fe_is_zero(&r.z))
        return -1;
    fe_inv(&zinv, &r.z);
    fe_mul(&zinv2, &zinv, &zinv);
    fe_mul(&zinv3, &zinv2, &zinv);
    fe_mul(out_x, &r.x, &zinv2);
    fe_mul(out_y, &r.y, &zinv3);
    return 0;
}

int btd_p256_scalar_valid(const uint8_t priv[32]) {
    fe_t s;
    fe_from_le(&s, priv);
    if(fe_is_zero(&s) || fe_cmp(&s, &N) >= 0)
        return 0;
    return 1;
}

int btd_p256_public_key(const uint8_t priv[32], uint8_t pub[64]) {
    jac_t g;
    fe_t x, y;
    if(!btd_p256_scalar_valid(priv))
        return -1;
    g.x = GX;
    g.y = GY;
    fe_clear(&g.z);
    g.z.v[0] = 1;
    g.inf = 0;
    if(scalar_mul(priv, &g, &x, &y) != 0)
        return -1;
    fe_to_le(pub, &x);
    fe_to_le(pub + 32, &y);
    return 0;
}

int btd_p256_shared_secret(const uint8_t priv[32], const uint8_t peer_pub[64],
        uint8_t secret[32]) {
    jac_t q;
    fe_t sx, sy;
    if(!btd_p256_scalar_valid(priv))
        return -1;
    if(!fe_from_le(&q.x, peer_pub) || !fe_from_le(&q.y, peer_pub + 32))
        return -1;
    if(!point_on_curve(&q.x, &q.y))
        return -1;
    fe_clear(&q.z);
    q.z.v[0] = 1;
    q.inf = 0;
    if(scalar_mul(priv, &q, &sx, &sy) != 0)
        return -1;
    (void)sy;
    fe_to_le(secret, &sx);
    return 0;
}
