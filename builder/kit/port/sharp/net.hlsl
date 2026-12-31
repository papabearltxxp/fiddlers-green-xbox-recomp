// One 3x3 convolution of the sharpening network (RRDBNet), eight dots of a row and four output channels per thread.
cbuffer C : register(b0) { uint W, H, R, Go; uint woff, boff, S, lrelu; float s1, s2, a1, a2; uint Gt, Y0, Y1, z2; };
Buffer<float4> X0 : register(t0), X1 : register(t1), X2 : register(t2), X3 : register(t3), X4 : register(t4), A1 : register(t5), A2 : register(t6), K : register(t7);
RWBuffer<float4> O : register(u0);

void add(Buffer<float4> X, uint G, uint gb, uint og, uint x0, uint y, inout float4 a[8])
{
    [loop] for (uint dy = 0; dy < 3; dy++) {
        int yy = (int)(y + dy) - 1;
        if (yy < 0 || (uint)yy / H != y / H) continue;                      // images of a batch lie below one another
        uint row = ((uint)yy >> S) * (W >> S);
        [loop] for (uint g = 0; g < G; g++) {
            float4 f[10]; uint i, d, p;
            [unroll] for (i = 0; i < 10; i++) { int xx = (int)(x0 + i) - 1; f[i] = xx >= 0 && xx < (int)W ? X[(row + ((uint)max(xx, 0) >> S)) * G + g] : 0; }
            uint k = woff + ((og * Gt + gb + g) * 9 + dy * 3) * 4;
            [unroll] for (d = 0; d < 3; d++) {
                float4x4 M = { K[k + d * 4], K[k + d * 4 + 1], K[k + d * 4 + 2], K[k + d * 4 + 3] };
                [unroll] for (p = 0; p < 8; p++) a[p] += mul(M, f[p + d]);
            }
        }
    }
}

[numthreads(4, 4, 2)] void main(uint3 t : SV_DispatchThreadID)
{
    uint x0 = t.x * 8, y = t.y + Y0, og = t.z, p; float4 a[8];
    if (x0 >= W || y >= Y1 || og >= Go) return;
    float4 b = K[boff + og]; [unroll] for (p = 0; p < 8; p++) a[p] = b;
    add(X0, G0, 0, og, x0, y, a);
#if NS > 1
    add(X1, 8, 16, og, x0, y, a);
#endif
#if NS > 2
    add(X2, 8, 24, og, x0, y, a);
#endif
#if NS > 3
    add(X3, 8, 32, og, x0, y, a);
#endif
#if NS > 4
    add(X4, 8, 40, og, x0, y, a);
#endif
    [unroll] for (p = 0; p < 8; p++) if (x0 + p < W) {
        uint i = (y * W + x0 + p) * Go + og; float4 v = a[p];
        if (lrelu) v = v > 0 ? v : v * 0.2;
        if (a1 != 0) v = v * s1 + A1[i] * a1;
        if (a2 != 0) v = v * s2 + A2[i] * a2;
        O[i] = v;
    }
}
