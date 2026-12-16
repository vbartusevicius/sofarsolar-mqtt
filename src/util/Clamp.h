#ifndef SOFAR_CLAMP_H
#define SOFAR_CLAMP_H

template <typename T>
inline T clampVal(T v, T lo, T hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

#endif // SOFAR_CLAMP_H
