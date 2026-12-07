#include <string.h>
#include "FloatToInt.h"
#include <stddef.h>
#include "Mesh.h"
#include "MeshVertex.h"
#include "FileBuffer.h"
#include "Graphics.h"
#include "Frontend.h"
#include <stdio.h>

Mesh *g_meshes[4096];
int g_meshCount;
int g_meshTotalSize;

// FUNCTION: CMR2 0x004ab710
int Mesh_GetField0x10(Mesh *pMesh)
{
    return pMesh->field_0x10;
}

// FUNCTION: CMR2 0x004ab7e0
void Mesh_Free(void *pMesh)
{
    int i;
    int j;

    for (i = 0; i < 4096; i++) {
        if (g_meshes[i] != NULL && g_meshes[i] == pMesh)
            goto found;
    }
    return;
found:
    g_meshTotalSize -= ((Mesh *)pMesh)->sizeUnits;
    for (j = 0; j < g_meshes[i]->partCount; j++) {
        CFileBuffer::FreeGenericFileBuffer(g_meshes[i]->pParts[j]->pData);
        g_meshes[i]->pParts[j]->pData = NULL;
        CFileBuffer::FreeGenericFileBuffer(g_meshes[i]->pParts[j]);
        g_meshes[i]->pParts[j] = NULL;
    }
    g_meshes[i] = NULL;
    g_meshCount--;
}

// FUNCTION: CMR2 0x004ab8a0
Mesh *Mesh_Alloc(void)
{
    int i;

    for (i = 0; i < sizeof(g_meshes) / sizeof(g_meshes[0]); i++) {
        if (g_meshes[i] == NULL) {
            g_meshes[i] = (Mesh *)CFileBuffer::AllocateLockedBuffer(sizeof(Mesh));
            g_meshes[i]->field_0x118 = 0;
            if (i != g_meshCount)
                return NULL;
            g_meshCount++;
            return g_meshes[i];
        }
    }
    return NULL;
}

// FUNCTION: CMR2 0x004ab8f0
void Mesh_SetVertexColours(Mesh *pMesh, BYTE *pRGB)
{
    int i;
    int v;

    for (i = 0; i < pMesh->triangleCount; i++) {
        for (v = 0; v < 3; v++) {
            pMesh->pTriangles[i].colour[v][0] = pRGB[0];
            pMesh->pTriangles[i].colour[v][1] = pRGB[1];
            pMesh->pTriangles[i].colour[v][2] = pRGB[2];
        }
    }
    Mesh_Rebuild(pMesh);
}

// FUNCTION: CMR2 0x004ab960
void Mesh_SetVertexAlpha(Mesh *pMesh, BYTE alpha)
{
    int i;
    int v;

    for (i = 0; i < pMesh->triangleCount; i++) {
        for (v = 0; v < 3; v++)
            pMesh->pTriangles[i].colour[v][3] = alpha;
    }
    Mesh_Rebuild(pMesh);
}

// Shuffles the RGBA bytes stored for one triangle vertex into the D3D ARGB
// layout expected by the vertex buffer.
#define MESH_SET_VERTEX_COLOUR(v)                                                   \
    do {                                                                            \
        colour = *(DWORD *)pMesh->pTriangles[i].colour[v];                          \
        BYTE *pc = (BYTE *)&colour;                                                 \
        *(DWORD *)(pVertexData + pMesh->pTriangles[i].vertexIndex[v] * 0x30 + 0x18) \
            = (pc[3] << 24) | (pc[0] << 16) | (pc[1] << 8) | pc[2];                 \
    } while (0)

// Re-writes the vertex colours of the locked copy of the vertex array (shuffling
// the stored RGBA bytes into the D3D ARGB layout) and uploads the whole array
// into the mesh's shared vertex buffer.
// FUNCTION: CMR2 0x004b1ea0
void Mesh_Rebuild(Mesh *pMesh)
{
    BYTE *pVertexData;
    int vertexCount;
    int n;
    int i;
    DWORD colour;
    void *pVertices;

    vertexCount = pMesh->field_0x10;
    pVertexData = (BYTE *)pMesh->pVertexData;
    n = pMesh->triangleCount;
    for (i = 0; i < n; i++) {
        MESH_SET_VERTEX_COLOUR(0);
        MESH_SET_VERTEX_COLOUR(1);
        MESH_SET_VERTEX_COLOUR(2);
    }

    pVertices = Gfx_LockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[pMesh->vertexBufferIndex]);
    memcpy((char *)pVertices + pMesh->vertexOffset * 0x30, pMesh->pVertexData,
           vertexCount * 0x30);
    Gfx_UnlockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[pMesh->vertexBufferIndex]);
}

// GLOBAL: CMR2 0x0052101c
char g_strVertexBufferFull[] =
    "Failed to add shape to vertex buffer\nTrack block with too many vertices will be transparent\n"
    "Requested Vertices : %d  Limit : %d";

// Groups the triangles of a mesh by texture into index lists (once).
// Capture each part's index count before scanning or rebasing its indices,
// as in the original. Texture changes start a new contiguous group.
// FUNCTION: CMR2 0x004b1ac0
void Mesh_BuildParts(Mesh *pMesh)
{
    MeshPart **ppPart;
    int count;
    int last;
    int i;
    int k;
    int n;
    int lo;
    int hi;
    unsigned short *pIndex;

    if (pMesh->partCount > 0)
        return;
    count = 0;
    last = -99;
    for (i = 0; i < pMesh->triangleCount; i++) {
        if (last != pMesh->pTriangles[i].textures[0]) {
            last = pMesh->pTriangles[i].textures[0];
            count++;
        }
    }
    pMesh->partCount = count;
    if (count > 0) {
        ppPart = pMesh->pParts;
        for (i = count; i != 0; i--)
            *ppPart++ = (MeshPart *)CFileBuffer::AllocateLockedBuffer(sizeof(MeshPart));
    }
    count = 0;
    last = -99;
    ppPart = pMesh->pParts - 1;
    for (i = 0; i < pMesh->triangleCount; i++) {
        n = pMesh->pTriangles[i].textures[0];
        if (last != n) {
            count++;
            ppPart++;
            last = n;
            (*ppPart)->indexCount = 0;
            (*ppPart)->texture = pMesh->pTriangles[i].textures[0];
            (*ppPart)->field_0x4 = pMesh->pTriangles[i].textures[1];
        }
        for (k = 3; k != 0; k--)
            (*ppPart)->indexCount++;
    }
    if (count > 0) {
        ppPart = pMesh->pParts;
        for (i = count; i != 0; i--) {
            (*ppPart)->pData = (unsigned short *)CFileBuffer::AllocateLockedBuffer((*ppPart)->indexCount << 1);
            ppPart++;
        }
    }
    count = 0;
    last = -99;
    ppPart = pMesh->pParts - 1;
    for (i = 0; i < pMesh->triangleCount; i++) {
        n = pMesh->pTriangles[i].textures[0];
        if (last != n) {
            last = n;
            count++;
            ppPart++;
            (*ppPart)->indexCount = 0;
        }
        for (k = 0; k < 3; k++) {
            (*ppPart)->pData[(*ppPart)->indexCount] = pMesh->pTriangles[i].vertexIndex[k];
            (*ppPart)->indexCount++;
        }
    }
    if (count > 0) {
        for (i = 0; i < count; i++) {
            hi = -1;
            lo = 999;
            n = pMesh->pParts[i]->indexCount;
            for (k = 0; k < n; k++) {
                if (pMesh->pParts[i]->pData[k] < lo) {
                    lo = pMesh->pParts[i]->pData[k];
                    pMesh->pParts[i]->minIndex = lo;
                }
                if ((int)pMesh->pParts[i]->pData[k] > hi) {
                    hi = pMesh->pParts[i]->pData[k];
                    pMesh->pParts[i]->maxIndex = hi;
                }
            }
        }
        for (i = 0; i < count; i++) {
            n = pMesh->pParts[i]->indexCount;
            for (k = 0; k < n; k++)
                pMesh->pParts[i]->pData[k] -= (short)pMesh->pParts[i]->minIndex;
        }
    }
}

// Copies the vertices of a mesh into the first shared vertex buffer with
// room for them.
// FUNCTION: CMR2 0x004b1d00
void Mesh_UploadVertices(Mesh *pMesh)
{
    int i;
    void *pVertices;

    for (i = 0; i < 100; i++) {
        if ((unsigned int)(CGraphics::m_pTextureManager->vertexBufferFill[i] + pMesh->field_0x10) < 2000) {
            pVertices = Gfx_LockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[i]);
            memcpy((BYTE *)pVertices + CGraphics::m_pTextureManager->vertexBufferFill[i] * 0x30, pMesh->pVertexData,
                   pMesh->field_0x10 * 0x30);
            Gfx_UnlockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[i]);
            pMesh->vertexBufferIndex = i;
            pMesh->vertexOffset = CGraphics::m_pTextureManager->vertexBufferFill[i];
            CGraphics::m_pTextureManager->vertexBufferFill[i] += pMesh->field_0x10;
            return;
        }
    }
    sprintf(CFrontend::m_stringDest, g_strVertexBufferFull,
            CGraphics::m_pTextureManager->vertexBufferFill[i] + pMesh->field_0x10, 2000);
}

// Copies the (changed) vertices of a mesh back into its slot of the vertex buffer.
// FUNCTION: CMR2 0x004b2020
void Mesh_RefreshVertices(Mesh *pMesh)
{
    void *pVertices;

    pVertices = Gfx_LockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[pMesh->vertexBufferIndex]);
    memcpy((BYTE *)pVertices + pMesh->vertexOffset * 0x30, pMesh->pVertexData, pMesh->field_0x10 * 0x30);
    Gfx_UnlockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[pMesh->vertexBufferIndex]);
}

// Sets the diffuse colour of every vertex of a mesh and refreshes its vertex buffer copy.
// FUNCTION: CMR2 0x004b2090
void Mesh_SetColourAndRefresh(Mesh *pMesh, DWORD colour)
{
    DWORD *p;
    int count;
    int i;
    void *pVertices;

    count = pMesh->field_0x10;
    p = pMesh->pVertexData;
    for (i = 0; i < count; i++)
        p[i * 12 + 6] = colour;
    pVertices = Gfx_LockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[pMesh->vertexBufferIndex]);
    memcpy((BYTE *)pVertices + pMesh->vertexOffset * 0x30, pMesh->pVertexData, count * 0x30);
    Gfx_UnlockVertexBuffer(CGraphics::m_pTextureManager->pVertexBuffers[pMesh->vertexBufferIndex]);
}

// Meshes cloned from others (see Mesh_CloneInto).
// GLOBAL: CMR2 0x00667364
short g_meshCloneBase[4096];
// GLOBAL: CMR2 0x00677124
Mesh *g_meshClones[4096];
// GLOBAL: CMR2 0x0067f22c
int g_meshCloneCount;

// FUNCTION: CMR2 0x004ab9c0
void Mesh_ResetCloneCount(void)
{
    g_meshCloneCount = 0;
}

// Clones a mesh and moves its vertices (positions and normals) into the
// local space of pSource->matrix, with the matrix axes
// normalised; the clone gets its own parts and vertex buffer slot.
// match 69%: below the 90% bar; kept as FUNCTION on purpose so reccmp measures it (see CONVENCIONES)
// FUNCTION: CMR2 0x004abaf0
Mesh *Mesh_CloneInto(Mesh *pSrc, StageObject *pSource)
{
    FixMatrix m;
    FixVector v;
    FixVector d;
    FixVector r;
    FixVector dn;
    FixVector rn;
    Mesh *pMesh;
    int i;
    int off;
    int k;

    g_meshCloneBase[g_meshCloneCount] = (short)g_meshCount;
    pMesh = Mesh_Alloc();
    g_meshClones[g_meshCloneCount] = pMesh;
    g_meshCloneCount++;
    *(int *)pMesh->field_0x108 = *(int *)pSrc->field_0x108;
    pMesh->pCollisionRecords = NULL;
    pMesh->sizeUnits = 0;
    pMesh->field_0x111 = pSrc->field_0x111;
    pMesh->lodIndex = pSrc->lodIndex;
    pMesh->lodCount = pSrc->lodCount;
    pMesh->field_0x118 = 0;
    pMesh->field_0x11c = 0;
    pMesh->field_0x114 = pSrc->field_0x114;
    for (k = 0; k < 0xc; k++)
        pMesh->field_0x0[k] = pSrc->field_0x0[k];
    pMesh->field_0x10 = pSrc->field_0x10;
    pMesh->pVertexData = (DWORD *)CFileBuffer::AllocateLockedBuffer(pMesh->field_0x10 * sizeof(MeshVertexF));
    for (i = 0; i < pMesh->field_0x10; i++)
        memcpy(&((MeshVertexF *)pMesh->pVertexData)[i], &((MeshVertexF *)pSrc->pVertexData)[i], sizeof(MeshVertexF));
    pMesh->triangleCount = pSrc->triangleCount;
    pMesh->pTriangles = (MeshTriangle *)CFileBuffer::AllocateLockedBuffer(pMesh->triangleCount * sizeof(MeshTriangle));
    for (i = 0; i < pMesh->triangleCount; i++)
        memcpy(&pMesh->pTriangles[i], &pSrc->pTriangles[i], sizeof(MeshTriangle));
    pMesh->pField20 = CFileBuffer::AllocateLockedBuffer(pMesh->triangleCount * 0x14);
    for (i = 0, off = 0; i < pMesh->triangleCount; i++, off += 0x14)
        memcpy((BYTE *)pMesh->pField20 + off, (BYTE *)pSrc->pField20 + off, 0x14);
    pMesh->pLightLevels = (int *)CFileBuffer::AllocateLockedBuffer(pMesh->field_0x10 << 2);
    for (i = 0; i < pMesh->field_0x10; i++)
        pMesh->pLightLevels[i] = pSrc->pLightLevels[i];
    pMesh->field_0x104[0] = pSrc->field_0x104[0];
    pMesh->flags = pSrc->flags;
    pMesh->field_0x2c = pSrc->field_0x2c;

    FixMatrix_GetRight(&v, &pSource->matrix);
    FIX_NORMALIZE_INTO(v, v);
    FixMatrix_SetRight(&v, &m);
    FixMatrix_GetUp(&v, &pSource->matrix);
    FIX_NORMALIZE_INTO(v, v);
    FixMatrix_SetUp(&v, &m);
    FixMatrix_GetForward(&v, &pSource->matrix);
    FIX_NORMALIZE_INTO(v, v);
    FixMatrix_SetForward(&v, &m);
    FixMatrix_GetPosition(&v, &pSource->matrix);
    FixMatrix_SetPosition(&v, &m);
    for (i = 0; i < pMesh->field_0x10; i++) {
        d.x = (int)FTOI(__int64, X87S_MUL(((MeshVertexF *)pMesh->pVertexData)[i].x, CGraphics::m_65536)) - v.x;
        d.y = (int)FTOI(__int64, X87S_MUL(((MeshVertexF *)pMesh->pVertexData)[i].y, CGraphics::m_65536)) - v.y;
        d.z = (int)FTOI(__int64, X87S_MUL(((MeshVertexF *)pMesh->pVertexData)[i].z, CGraphics::m_65536)) - v.z;
        FixMatrix_InverseRotateVector(&r, &d, &m);
        ((MeshVertexF *)pMesh->pVertexData)[i].x = X87S_MUL(X87S_FILD(float, r.x), CGraphics::m_oneOver65536);
        ((MeshVertexF *)pMesh->pVertexData)[i].y = X87S_MUL(X87S_FILD(float, r.y), CGraphics::m_oneOver65536);
        ((MeshVertexF *)pMesh->pVertexData)[i].z = X87S_MUL(X87S_FILD(float, r.z), CGraphics::m_oneOver65536);
        dn.x = (int)FTOI(__int64, X87S_MUL(((MeshVertexF *)pMesh->pVertexData)[i].nx, CGraphics::m_65536));
        dn.y = (int)FTOI(__int64, X87S_MUL(((MeshVertexF *)pMesh->pVertexData)[i].ny, CGraphics::m_65536));
        dn.z = (int)FTOI(__int64, X87S_MUL(((MeshVertexF *)pMesh->pVertexData)[i].nz, CGraphics::m_65536));
        FixMatrix_InverseRotateVector(&rn, &dn, &m);
        ((MeshVertexF *)pMesh->pVertexData)[i].nx = X87S_MUL(X87S_FILD(float, rn.x), CGraphics::m_oneOver65536);
        ((MeshVertexF *)pMesh->pVertexData)[i].ny = X87S_MUL(X87S_FILD(float, rn.y), CGraphics::m_oneOver65536);
        ((MeshVertexF *)pMesh->pVertexData)[i].nz = X87S_MUL(X87S_FILD(float, rn.z), CGraphics::m_oneOver65536);
    }
    Mesh_BuildParts(pMesh);
    Mesh_UploadVertices(pMesh);
    return pMesh;
}

extern int g_stageObjectMeshCount;
extern int g_sectorCount;
extern Sector *g_sectors[14096];

// Static stage objects (see StageObject in Sector.h).
// GLOBAL: CMR2 0x00669364
StageObject *g_stageObjects[6000];

// FUNCTION: CMR2 0x004ab9b0
StageObject *StageObject_GetNext(StageObject *pObject)
{
    return pObject->pNext;
}

// Frees the mesh parts of every stage object and empties the table and the
// vertex buffers.
// FUNCTION: CMR2 0x004ab720
void StageObject_FreeAll(void)
{
    StageObject **pSlot;
    Mesh *pMesh;
    int i;

    pSlot = g_stageObjects;
    do {
        if (*pSlot != NULL) {
            pMesh = (*pSlot)->pMesh;
            if (pMesh != NULL) {
                g_meshTotalSize -= pMesh->sizeUnits;
                for (i = 0; i < pMesh->partCount; i++) {
                    CFileBuffer::FreeGenericFileBuffer(pMesh->pParts[i]->pData);
                    pMesh->pParts[i]->pData = NULL;
                    CFileBuffer::FreeGenericFileBuffer(pMesh->pParts[i]);
                    pMesh->pParts[i] = NULL;
                }
            }
            *pSlot = NULL;
            g_stageObjectMeshCount--;
        }
        for (i = 0; i < 100; i++)
            CGraphics::m_pTextureManager->vertexBufferFill[i] = 0;
        pSlot++;
        CGraphics::m_pTextureManager->field_0x348 = 0;
    } while ((INT_PTR)pSlot < (INT_PTR)&g_stageObjects[6000]);
}

// Frees every cloned mesh (and the parts of its source mesh slot).
// FUNCTION: CMR2 0x004ab9d0
void Mesh_FreeClones(void)
{
    Mesh **ppClone;
    short *pBase;
    Mesh *pClone;
    int n;
    int i;

    if (g_meshCloneCount > 0) {
        ppClone = g_meshClones;
        pBase = g_meshCloneBase;
        n = g_meshCloneCount;
        do {
            pClone = *ppClone;
            if (pClone != NULL) {
                if (pClone->pVertexData != NULL) {
                    CFileBuffer::FreeGenericFileBuffer(pClone->pVertexData);
                    pClone->pVertexData = NULL;
                }
                if (pClone->pTriangles != NULL) {
                    CFileBuffer::FreeGenericFileBuffer(pClone->pTriangles);
                    pClone->pTriangles = NULL;
                }
                if (pClone->pField20 != NULL) {
                    CFileBuffer::FreeGenericFileBuffer(pClone->pField20);
                    pClone->pField20 = NULL;
                }
                if (pClone->pLightLevels != NULL) {
                    CFileBuffer::FreeGenericFileBuffer(pClone->pLightLevels);
                    pClone->pLightLevels = NULL;
                }
                if (g_meshes[(unsigned short)*pBase] != NULL) {
                    for (i = 0; i < pClone->partCount; i++) {
                        CFileBuffer::FreeGenericFileBuffer(pClone->pParts[i]->pData);
                        pClone->pParts[i]->pData = NULL;
                        CFileBuffer::FreeGenericFileBuffer(pClone->pParts[i]);
                        pClone->pParts[i] = NULL;
                    }
                    g_meshes[(unsigned short)*pBase] = NULL;
                    g_meshCount--;
                }
                CFileBuffer::FreeGenericFileBuffer(*ppClone);
                *ppClone = NULL;
                g_meshCloneCount--;
            }
            pBase++;
            ppClone++;
        } while (--n != 0);
    }
}

// Recreates the vertex buffers and uploads every mesh LOD in use again
// (meshes, sector ground meshes, stage objects), e.g. after a device reset.
// FUNCTION: CMR2 0x004b2110
void Mesh_ReuploadAll(void)
{
    unsigned int i;

    CGraphics::ReleaseVertexBuffers();
    CGraphics::AllocateSharedVertexBuffers();
    for (i = 0; i < (unsigned int)g_meshCount; i++) {
        if (g_meshes[i] != NULL)
            Mesh_UploadVertices((Mesh *)((BYTE *)g_meshes[i] + g_meshes[i]->lodIndex * offsetof(Mesh, field_0x108)));
    }
    for (i = 0; i < (unsigned int)g_sectorCount; i++) {
        if (g_sectors[i] != NULL && g_sectors[i]->pMesh != NULL)
            Mesh_UploadVertices((Mesh *)((BYTE *)g_sectors[i]->pMesh + g_sectors[i]->pMesh->lodIndex * offsetof(Mesh, field_0x108)));
    }
    for (i = 0; i < (unsigned int)g_stageObjectMeshCount; i++) {
        if (g_stageObjects[i] != NULL)
            Mesh_UploadVertices((Mesh *)((BYTE *)g_stageObjects[i]->pMesh + g_stageObjects[i]->pMesh->lodIndex * offsetof(Mesh, field_0x108)));
    }
}
