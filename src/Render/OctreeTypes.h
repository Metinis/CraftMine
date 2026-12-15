// Layout of the block octree, shared by VoxelOctree.cpp and the GLSL shaders.
//
// The octree covers a cube of 512 blocks around the camera. Its nodes have a child index and two
// child masks: bits 0-7 = children with anything in them, bits 8-15 = with opaque blocks. Present
// children are stored next to each other. Nodes of 16 blocks have bricks of 8x8x8 blocks as
// children, found through a list of brick numbers.
//
// The last three levels are inside of the brick. Their child masks have fixed places: one byte for
// the whole brick, 8 bytes for its parts of 4 blocks, 64 bytes for those of 2 blocks, all in
// Morton order (bits z y x). The block IDs follow in x, y, z order.
#ifndef CRAFTMINE_OCTREETYPES_H
#define CRAFTMINE_OCTREETYPES_H

#define OCTREE_SIZE 512
#define OCTREE_TOP_LEVEL 8     // log2 of the size of the root's children
#define OCTREE_BRICK_LEVEL 3   // log2 of the size of a brick
#define OCTREE_OPAQUE_SHIFT 8

// Words (32 bit) inside of a brick; the masks of opaque blocks follow those of all blocks
#define BRICK_MASK_ROOT 0      // any | opaque << 8
#define BRICK_MASKS_4 1        // 2 words any, 2 words opaque
#define BRICK_MASKS_2 5        // 16 words any, 16 words opaque
#define BRICK_IDS 37           // 128 words, 4 IDs each
#define BRICK_WORDS 168

// Per block ID: flags, tiles of the faces +x -x +y -y, tiles of +z -z
#define BLOCK_WORDS 3
#define BLOCK_CUTOUT 1         // has transparent texels: alpha tested
#define BLOCK_CROSS 2          // flower: two crossed planes
#define BLOCK_LOWERED 4        // lava: the top is 0.2 blocks lower

#endif
