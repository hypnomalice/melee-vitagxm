#include <assert.h>
#include <dolphin/mtx.h>

void C_MTXMultVec(const Mtx m, const Vec* src, Vec* dst) {
  f32 sx, sy, sz;

  assert(m && "MTXMultVec():  NULL MtxPtr 'm' ");
  assert(src && "MTXMultVec():  NULL VecPtr 'src' ");
  assert(dst && "MTXMultVec():  NULL VecPtr 'dst' ");

  sx = src->x;
  sy = src->y;
  sz = src->z;
  dst->x = m[0][3] + (m[0][2] * sz + (m[0][0] * sx + m[0][1] * sy));
  dst->y = m[1][3] + (m[1][2] * sz + (m[1][0] * sx + m[1][1] * sy));
  dst->z = m[2][3] + (m[2][2] * sz + (m[2][0] * sx + m[2][1] * sy));
}

void C_MTXMultVecArray(const Mtx m, const Vec* srcBase, Vec* dstBase, u32 count) {
  const f32 m00 = m[0][0], m01 = m[0][1], m02 = m[0][2], m03 = m[0][3];
  const f32 m10 = m[1][0], m11 = m[1][1], m12 = m[1][2], m13 = m[1][3];
  const f32 m20 = m[2][0], m21 = m[2][1], m22 = m[2][2], m23 = m[2][3];
  u32 i;

  assert(m && "MTXMultVecArray():  NULL MtxPtr 'm' ");
  assert(srcBase && "MTXMultVecArray():  NULL VecPtr 'srcBase' ");
  assert(dstBase && "MTXMultVecArray():  NULL VecPtr 'dstBase' ");
  assert(count > 1 && "MTXMultVecArray():  count must be greater than 1.");

  for (i = 0; i < count; i++) {
    const f32 sx = srcBase[i].x;
    const f32 sy = srcBase[i].y;
    const f32 sz = srcBase[i].z;
    dstBase[i].x = m03 + (m02 * sz + (m00 * sx + m01 * sy));
    dstBase[i].y = m13 + (m12 * sz + (m10 * sx + m11 * sy));
    dstBase[i].z = m23 + (m22 * sz + (m20 * sx + m21 * sy));
  }
}

void C_MTXMultVecSR(const Mtx m, const Vec* src, Vec* dst) {
  f32 sx, sy, sz;

  assert(m && "MTXMultVecSR():  NULL MtxPtr 'm' ");
  assert(src && "MTXMultVecSR():  NULL VecPtr 'src' ");
  assert(dst && "MTXMultVecSR():  NULL VecPtr 'dst' ");

  sx = src->x;
  sy = src->y;
  sz = src->z;
  dst->x = m[0][2] * sz + (m[0][0] * sx + m[0][1] * sy);
  dst->y = m[1][2] * sz + (m[1][0] * sx + m[1][1] * sy);
  dst->z = m[2][2] * sz + (m[2][0] * sx + m[2][1] * sy);
}

void C_MTXMultVecArraySR(const Mtx m, const Vec* srcBase, Vec* dstBase, u32 count) {
  const f32 m00 = m[0][0], m01 = m[0][1], m02 = m[0][2];
  const f32 m10 = m[1][0], m11 = m[1][1], m12 = m[1][2];
  const f32 m20 = m[2][0], m21 = m[2][1], m22 = m[2][2];
  u32 i;

  assert(m && "MTXMultVecArraySR():  NULL MtxPtr 'm' ");
  assert(srcBase && "MTXMultVecArraySR():  NULL VecPtr 'srcBase' ");
  assert(dstBase && "MTXMultVecArraySR():  NULL VecPtr 'dstBase' ");
  assert(count > 1 && "MTXMultVecArraySR():  count must be greater than 1.");

  for (i = 0; i < count; i++) {
    const f32 sx = srcBase[i].x;
    const f32 sy = srcBase[i].y;
    const f32 sz = srcBase[i].z;
    dstBase[i].x = m02 * sz + (m00 * sx + m01 * sy);
    dstBase[i].y = m12 * sz + (m10 * sx + m11 * sy);
    dstBase[i].z = m22 * sz + (m20 * sx + m21 * sy);
  }
}

void C_MTXROMultVecArray(const ROMtx m, const Vec *srcBase, Vec *dstBase, u32 count)
{
  u32 i;
  Vec vTmp;

  assert(m && "MTXROMultVecArray():  NULL MtxPtr 'm' ");
  assert(srcBase && "MTXROMultVecArray():  NULL VecPtr 'srcBase' ");
  assert(dstBase && "MTXROMultVecArray():  NULL VecPtr 'dstBase' ");

  for(i = 0; i < count; i++) {
    vTmp.x = (m[0][0] * srcBase->x) + (m[1][0] * srcBase->y) + (m[2][0] * srcBase->z) + m[3][0];
    vTmp.y = (m[0][1] * srcBase->x) + (m[1][1] * srcBase->y) + (m[2][1] * srcBase->z) + m[3][1];
    vTmp.z = (m[0][2] * srcBase->x) + (m[1][2] * srcBase->y) + (m[2][2] * srcBase->z) + m[3][2];
    dstBase->x = vTmp.x;
    dstBase->y = vTmp.y;
    dstBase->z = vTmp.z;
    srcBase++;
    dstBase++;
  }
}
