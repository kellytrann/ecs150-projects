#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "LocalFileSystem.h"
#include "ufs.h"

using namespace std;

namespace {

int blocksForSize(int size) {
  if (size <= 0) {
    return 0;
  }
  return (size + UFS_BLOCK_SIZE - 1) / UFS_BLOCK_SIZE;
}

int bitmapBytes(int bitmapBlocks) {
  return bitmapBlocks * UFS_BLOCK_SIZE;
}

bool bitIsSet(const unsigned char *bitmap, int index) {
  // bitmap indexes are region-relative, and bit zero is the byte's LSB
  return (bitmap[index / 8] & (1U << (index % 8))) != 0;
}

void setBit(unsigned char *bitmap, int index, bool value) {
  unsigned char mask = static_cast<unsigned char>(1U << (index % 8));
  if (value) {
    bitmap[index / 8] |= mask;
  } else {
    bitmap[index / 8] &= static_cast<unsigned char>(~mask);
  }
}

int firstFreeBit(unsigned char *bitmap, int count) {
  // scan upward implementss required lowest-numbered-first polcy
  for (int index = 0; index < count; ++index) {
    if (!bitIsSet(bitmap, index)) {
      setBit(bitmap, index, true);
      return index;
    }
  }
  return -1;
}

bool validName(const string &name) {
  return !name.empty() && name.size() < DIR_ENT_NAME_SIZE &&
         name.find('/') == string::npos && name.find('\0') == string::npos;
}

string entryName(const dir_ent_t &entry) {
  size_t length = 0;
  while (length < DIR_ENT_NAME_SIZE && entry.name[length] != '\0') {
    ++length;
  }
  return string(entry.name, length);
}

void initializeInode(inode_t *inode, int type) {
  inode->type = type;
  inode->size = 0;
  for (int index = 0; index < DIRECT_PTRS; ++index) {
    inode->direct[index] = static_cast<unsigned int>(-1);
  }
}

bool inodeAllocated(const unsigned char *bitmap, int inodeNumber) {
  return bitIsSet(bitmap, inodeNumber);
}

int findDirectoryEntry(LocalFileSystem *fileSystem,
                       const inode_t &directory,
                       const string &name,
                       vector<unsigned char> *directoryData = NULL) {
  if (directory.type != UFS_DIRECTORY || directory.size < 0 ||
      directory.size % static_cast<int>(sizeof(dir_ent_t)) != 0) {
    return -EINVALIDINODE;
  }

  int blockCount = blocksForSize(directory.size);
  if (blockCount > DIRECT_PTRS) {
    return -EINVALIDINODE;
  }

  // read occcupied block so lookups work for multi-block directories
  vector<unsigned char> data(blockCount * UFS_BLOCK_SIZE, 0);
  for (int blockIndex = 0; blockIndex < blockCount; ++blockIndex) {
    unsigned int blockNumber = directory.direct[blockIndex];
    if (blockNumber == static_cast<unsigned int>(-1)) {
      return -EINVALIDINODE;
    }
    fileSystem->disk->readBlock(static_cast<int>(blockNumber),
                                &data[0] + blockIndex * UFS_BLOCK_SIZE);
  }

  int entryCount = directory.size / static_cast<int>(sizeof(dir_ent_t));
  for (int index = 0; index < entryCount; ++index) {
    dir_ent_t entry;
    memcpy(&entry, &data[0] + index * sizeof(dir_ent_t), sizeof(entry));
    if (entry.inum >= 0 && entryName(entry) == name) {
      if (directoryData != NULL) {
        *directoryData = data;
      }
      return entry.inum;
    }
  }

  if (directoryData != NULL) {
    *directoryData = data;
  }
  return -ENOTFOUND;
}

void writeDataBlocks(LocalFileSystem *fileSystem,
                     const inode_t &inode,
                     const vector<unsigned char> &contents,
                     int blockCount) {
  for (int index = 0; index < blockCount; ++index) {
    fileSystem->disk->writeBlock(
        static_cast<int>(inode.direct[index]),
        const_cast<unsigned char *>(&contents[0] + index * UFS_BLOCK_SIZE));
  }
}

}  // namespace

LocalFileSystem::LocalFileSystem(Disk *disk) {
  this->disk = disk;
}

void LocalFileSystem::readSuperBlock(super_t *super) {
  // superblock occupies block zero; only its struct-sized prefix matters
  unsigned char block[UFS_BLOCK_SIZE];
  disk->readBlock(0, block);
  memcpy(super, block, sizeof(super_t));
}

void LocalFileSystem::readInodeBitmap(super_t *super,
                                      unsigned char *inodeBitmap) {
  // caller proovides storage for the complete bitmap region
  for (int index = 0; index < super->inode_bitmap_len; ++index) {
    disk->readBlock(super->inode_bitmap_addr + index,
                    inodeBitmap + index * UFS_BLOCK_SIZE);
  }
}

void LocalFileSystem::writeInodeBitmap(super_t *super,
                                       unsigned char *inodeBitmap) {
  for (int index = 0; index < super->inode_bitmap_len; ++index) {
    disk->writeBlock(super->inode_bitmap_addr + index,
                     inodeBitmap + index * UFS_BLOCK_SIZE);
  }
}

void LocalFileSystem::readDataBitmap(super_t *super,
                                     unsigned char *dataBitmap) {
  // data bitmap indexes are relative to the data region, not the whole disk
  for (int index = 0; index < super->data_bitmap_len; ++index) {
    disk->readBlock(super->data_bitmap_addr + index,
                    dataBitmap + index * UFS_BLOCK_SIZE);
  }
}

void LocalFileSystem::writeDataBitmap(super_t *super,
                                      unsigned char *dataBitmap) {
  for (int index = 0; index < super->data_bitmap_len; ++index) {
    disk->writeBlock(super->data_bitmap_addr + index,
                     dataBitmap + index * UFS_BLOCK_SIZE);
  }
}

void LocalFileSystem::readInodeRegion(super_t *super, inode_t *inodes) {
  // copy the full inode-table region
  unsigned char *region = reinterpret_cast<unsigned char *>(inodes);
  for (int index = 0; index < super->inode_region_len; ++index) {
    disk->readBlock(super->inode_region_addr + index,
                    region + index * UFS_BLOCK_SIZE);
  }
}

void LocalFileSystem::writeInodeRegion(super_t *super, inode_t *inodes) {
  unsigned char *region = reinterpret_cast<unsigned char *>(inodes);
  for (int index = 0; index < super->inode_region_len; ++index) {
    disk->writeBlock(super->inode_region_addr + index,
                     region + index * UFS_BLOCK_SIZE);
  }
}

int LocalFileSystem::lookup(int parentInodeNumber, string name) {
  super_t super;
  readSuperBlock(&super);
  if (parentInodeNumber < 0 || parentInodeNumber >= super.num_inodes) {
    return -EINVALIDINODE;
  }

  vector<unsigned char> inodeBitmap(bitmapBytes(super.inode_bitmap_len));
  readInodeBitmap(&super, &inodeBitmap[0]);
  if (!inodeAllocated(&inodeBitmap[0], parentInodeNumber)) {
    return -EINVALIDINODE;
  }

  vector<inode_t> inodes(bitmapBytes(super.inode_region_len) / sizeof(inode_t));
  readInodeRegion(&super, &inodes[0]);
  const inode_t &parent = inodes[parentInodeNumber];
  if (parent.type != UFS_DIRECTORY) {
    return -EINVALIDINODE;
  }

  return findDirectoryEntry(this, parent, name);
}

int LocalFileSystem::stat(int inodeNumber, inode_t *inode) {
  if (inode == NULL) {
    return -EINVALIDINODE;
  }

  super_t super;
  readSuperBlock(&super);
  if (inodeNumber < 0 || inodeNumber >= super.num_inodes) {
    return -EINVALIDINODE;
  }

  vector<unsigned char> inodeBitmap(bitmapBytes(super.inode_bitmap_len));
  readInodeBitmap(&super, &inodeBitmap[0]);
  if (!inodeAllocated(&inodeBitmap[0], inodeNumber)) {
    return -EINVALIDINODE;
  }

  vector<inode_t> inodes(bitmapBytes(super.inode_region_len) / sizeof(inode_t));
  readInodeRegion(&super, &inodes[0]);
  *inode = inodes[inodeNumber];
  return 0;
}

int LocalFileSystem::read(int inodeNumber, void *buffer, int size) {
  if (size < 0 || size > MAX_FILE_SIZE || (size > 0 && buffer == NULL)) {
    return -EINVALIDSIZE;
  }

  inode_t inode;
  if (stat(inodeNumber, &inode) < 0) {
    return -EINVALIDINODE;
  }
  if (inode.size < 0 || inode.size > MAX_FILE_SIZE) {
    return -EINVALIDINODE;
  }

  // reads always start at byte zero and stop at the smalller requested length
  int bytesToRead = min(size, inode.size);
  unsigned char block[UFS_BLOCK_SIZE];
  unsigned char *destination = static_cast<unsigned char *>(buffer);
  int bytesRead = 0;
  while (bytesRead < bytesToRead) {
    int blockIndex = bytesRead / UFS_BLOCK_SIZE;
    int blockOffset = bytesRead % UFS_BLOCK_SIZE;
    unsigned int blockNumber = inode.direct[blockIndex];
    if (blockNumber == static_cast<unsigned int>(-1)) {
      return -EINVALIDINODE;
    }
    disk->readBlock(static_cast<int>(blockNumber), block);
    int chunk = min(bytesToRead - bytesRead, UFS_BLOCK_SIZE - blockOffset);
    memcpy(destination + bytesRead, block + blockOffset, chunk);
    bytesRead += chunk;
  }
  return bytesRead;
}

int LocalFileSystem::create(int parentInodeNumber, int type, string name) {
  if (!validName(name)) {
    return -EINVALIDNAME;
  }
  if (type != UFS_DIRECTORY && type != UFS_REGULAR_FILE) {
    return -EINVALIDTYPE;
  }

  super_t super;
  readSuperBlock(&super);
  if (parentInodeNumber < 0 || parentInodeNumber >= super.num_inodes) {
    return -EINVALIDINODE;
  }

  vector<unsigned char> inodeBitmap(bitmapBytes(super.inode_bitmap_len));
  vector<unsigned char> dataBitmap(bitmapBytes(super.data_bitmap_len));
  readInodeBitmap(&super, &inodeBitmap[0]);
  readDataBitmap(&super, &dataBitmap[0]);
  vector<inode_t> inodes(bitmapBytes(super.inode_region_len) / sizeof(inode_t));
  readInodeRegion(&super, &inodes[0]);

  if (!inodeAllocated(&inodeBitmap[0], parentInodeNumber) ||
      inodes[parentInodeNumber].type != UFS_DIRECTORY) {
    return -EINVALIDINODE;
  }

  inode_t &parent = inodes[parentInodeNumber];
  vector<unsigned char> parentData;
  int existing = findDirectoryEntry(this, parent, name, &parentData);
  if (existing >= 0) {
    if (existing >= super.num_inodes ||
        !inodeAllocated(&inodeBitmap[0], existing)) {
      return -EINVALIDINODE;
    }
    return inodes[existing].type == type ? existing : -EINVALIDTYPE;
  }
  if (existing != -ENOTFOUND) {
    return existing;
  }

  if (parent.size < 0 || parent.size % static_cast<int>(sizeof(dir_ent_t)) != 0) {
    return -EINVALIDINODE;
  }

  // reserve resources in memory firsst so allocation failures leave disk intact
  int newInodeNumber = firstFreeBit(&inodeBitmap[0], super.num_inodes);
  if (newInodeNumber < 0) {
    return -ENOTENOUGHSPACE;
  }

  int parentOldBlocks = blocksForSize(parent.size);
  int parentNewSize = parent.size + static_cast<int>(sizeof(dir_ent_t));
  int parentNewBlocks = blocksForSize(parentNewSize);
  if (parentNewBlocks > DIRECT_PTRS) {
    return -ENOTENOUGHSPACE;
  }

  inode_t child;
  initializeInode(&child, type);
  vector<int> childBlocks;
  if (type == UFS_DIRECTORY) {
    int dataIndex = firstFreeBit(&dataBitmap[0], super.num_data);
    if (dataIndex < 0) {
      return -ENOTENOUGHSPACE;
    }
    childBlocks.push_back(dataIndex);
    child.direct[0] = static_cast<unsigned int>(super.data_region_addr + dataIndex);
    child.size = 2 * static_cast<int>(sizeof(dir_ent_t));
  }

  vector<int> parentBlocks;
  for (int index = parentOldBlocks; index < parentNewBlocks; ++index) {
    int dataIndex = firstFreeBit(&dataBitmap[0], super.num_data);
    if (dataIndex < 0) {
      return -ENOTENOUGHSPACE;
    }
    parentBlocks.push_back(dataIndex);
    parent.direct[index] = static_cast<unsigned int>(super.data_region_addr + dataIndex);
  }

  vector<unsigned char> updatedParentData(parentNewBlocks * UFS_BLOCK_SIZE, 0);
  if (!parentData.empty()) {
    memcpy(&updatedParentData[0], &parentData[0], parentData.size());
  }
  dir_ent_t newEntry;
  memset(&newEntry, 0, sizeof(newEntry));
  memcpy(newEntry.name, name.c_str(), name.size() + 1);
  newEntry.inum = newInodeNumber;
  memcpy(&updatedParentData[0] + parent.size, &newEntry, sizeof(newEntry));
  parent.size = parentNewSize;

  inodes[newInodeNumber] = child;
  if (type == UFS_DIRECTORY) {
    vector<unsigned char> childData(UFS_BLOCK_SIZE, 0);
    dir_ent_t entries[UFS_BLOCK_SIZE / sizeof(dir_ent_t)] = {};
    for (int index = 0;
         index < static_cast<int>(UFS_BLOCK_SIZE / sizeof(dir_ent_t));
         ++index) {
      entries[index].inum = -1;
    }
    // every new directory starts with links to itself and its parent
    memcpy(entries[0].name, ".", 2);
    entries[0].inum = newInodeNumber;
    memcpy(entries[1].name, "..", 3);
    entries[1].inum = parentInodeNumber;
    memcpy(&childData[0], entries, sizeof(entries));
    disk->writeBlock(static_cast<int>(child.direct[0]), &childData[0]);
  }
  writeDataBlocks(this, parent, updatedParentData, parentNewBlocks);
  writeInodeBitmap(&super, &inodeBitmap[0]);
  writeDataBitmap(&super, &dataBitmap[0]);
  writeInodeRegion(&super, &inodes[0]);
  return newInodeNumber;
}

int LocalFileSystem::write(int inodeNumber, const void *buffer, int size) {
  if (size < 0 || size > MAX_FILE_SIZE || (size > 0 && buffer == NULL)) {
    return -EINVALIDSIZE;
  }

  super_t super;
  readSuperBlock(&super);
  if (inodeNumber < 0 || inodeNumber >= super.num_inodes) {
    return -EINVALIDINODE;
  }

  vector<unsigned char> inodeBitmap(bitmapBytes(super.inode_bitmap_len));
  vector<unsigned char> dataBitmap(bitmapBytes(super.data_bitmap_len));
  readInodeBitmap(&super, &inodeBitmap[0]);
  readDataBitmap(&super, &dataBitmap[0]);
  if (!inodeAllocated(&inodeBitmap[0], inodeNumber)) {
    return -EINVALIDINODE;
  }
  vector<inode_t> inodes(bitmapBytes(super.inode_region_len) / sizeof(inode_t));
  readInodeRegion(&super, &inodes[0]);
  inode_t &inode = inodes[inodeNumber];
  if (inode.type != UFS_REGULAR_FILE) {
    return -EINVALIDTYPE;
  }
  if (inode.size < 0 || inode.size > MAX_FILE_SIZE) {
    return -EINVALIDINODE;
  }

  int oldBlockCount = blocksForSize(inode.size);
  int requestedBlockCount = blocksForSize(size);
  int availableNewBlocks = 0;
  for (int index = 0; index < super.num_data; ++index) {
    if (!bitIsSet(&dataBitmap[0], index)) {
      ++availableNewBlocks;
    }
  }
  // ereuse the file's current blocks, then add free blocks until space runs out
  int usedBlockCount = min(requestedBlockCount,
                           oldBlockCount + availableNewBlocks);
  int bytesWritten = min(size, usedBlockCount * UFS_BLOCK_SIZE);
  int finalBlockCount = blocksForSize(bytesWritten);

  vector<unsigned int> newPointers(finalBlockCount);
  for (int index = 0; index < min(oldBlockCount, finalBlockCount); ++index) {
    newPointers[index] = inode.direct[index];
  }
  for (int index = oldBlockCount; index < finalBlockCount; ++index) {
    int dataIndex = firstFreeBit(&dataBitmap[0], super.num_data);
    if (dataIndex < 0) {
      return -ENOTENOUGHSPACE;
    }
    newPointers[index] = static_cast<unsigned int>(super.data_region_addr + dataIndex);
  }


  vector<unsigned char> contents(finalBlockCount * UFS_BLOCK_SIZE, 0);
  const unsigned char *source = static_cast<const unsigned char *>(buffer);
  for (int index = 0; index < bytesWritten; ++index) {
    contents[index] = source[index];
  }
  for (int index = 0; index < finalBlockCount; ++index) {
    disk->writeBlock(static_cast<int>(newPointers[index]),
                     &contents[0] + index * UFS_BLOCK_SIZE);
    inode.direct[index] = newPointers[index];
  }

  for (int index = finalBlockCount; index < oldBlockCount; ++index) {
    int dataIndex = static_cast<int>(inode.direct[index]) - super.data_region_addr;
    if (dataIndex >= 0 && dataIndex < super.num_data) {
      setBit(&dataBitmap[0], dataIndex, false);
    }
  }
  for (int index = finalBlockCount; index < DIRECT_PTRS; ++index) {
    inode.direct[index] = static_cast<unsigned int>(-1);
  }
  inode.size = bytesWritten;

  if (finalBlockCount != oldBlockCount) {
    writeDataBitmap(&super, &dataBitmap[0]);
  }
  writeInodeRegion(&super, &inodes[0]);
  return bytesWritten;
}

int LocalFileSystem::unlink(int parentInodeNumber, string name) {
  if (!validName(name)) {
    return -EINVALIDNAME;
  }
  if (name == "." || name == "..") {
    return -EUNLINKNOTALLOWED;
  }

  super_t super;
  readSuperBlock(&super);
  if (parentInodeNumber < 0 || parentInodeNumber >= super.num_inodes) {
    return -EINVALIDINODE;
  }

  vector<unsigned char> inodeBitmap(bitmapBytes(super.inode_bitmap_len));
  vector<unsigned char> dataBitmap(bitmapBytes(super.data_bitmap_len));
  readInodeBitmap(&super, &inodeBitmap[0]);
  readDataBitmap(&super, &dataBitmap[0]);
  if (!inodeAllocated(&inodeBitmap[0], parentInodeNumber)) {
    return -EINVALIDINODE;
  }
  vector<inode_t> inodes(bitmapBytes(super.inode_region_len) / sizeof(inode_t));
  readInodeRegion(&super, &inodes[0]);
  inode_t &parent = inodes[parentInodeNumber];
  if (parent.type != UFS_DIRECTORY) {
    return -EINVALIDINODE;
  }

  vector<unsigned char> parentData;
  int childNumber = findDirectoryEntry(this, parent, name, &parentData);
  if (childNumber == -ENOTFOUND) {
    return 0;
  }
  if (childNumber < 0 || childNumber >= super.num_inodes ||
      !inodeAllocated(&inodeBitmap[0], childNumber)) {
    return -EINVALIDINODE;
  }

  inode_t &child = inodes[childNumber];

  if (child.type == UFS_DIRECTORY) {
    vector<unsigned char> childData;
    int result = findDirectoryEntry(this, child, "__no_such_entry__", &childData);
    if (result != -ENOTFOUND) {
      return result < 0 ? result : -EDIRNOTEMPTY;
    }
    int entryCount = child.size / static_cast<int>(sizeof(dir_ent_t));
    for (int index = 0; index < entryCount; ++index) {
      dir_ent_t entry;
      memcpy(&entry, &childData[0] + index * sizeof(dir_ent_t), sizeof(entry));
      string nameInChild = entryName(entry);
      if (entry.inum >= 0 && nameInChild != "." && nameInChild != "..") {
        return -EDIRNOTEMPTY;
      }
    }
  }

  if (parent.size < 0 || parent.size % static_cast<int>(sizeof(dir_ent_t)) != 0) {
    return -EINVALIDINODE;
  }
  int parentEntryCount = parent.size / static_cast<int>(sizeof(dir_ent_t));
  int removedIndex = -1;
  for (int index = 0; index < parentEntryCount; ++index) {
    dir_ent_t entry;
    memcpy(&entry, &parentData[0] + index * sizeof(dir_ent_t), sizeof(entry));
    if (entry.inum == childNumber && entryName(entry) == name) {
      removedIndex = index;
      break;
    }
  }
  if (removedIndex < 0) {
    return -EINVALIDINODE;
  }

  // sompact the parent's entry array so its size and block count can shrink
  for (int index = removedIndex; index + 1 < parentEntryCount; ++index) {
    memcpy(&parentData[0] + index * sizeof(dir_ent_t),
           &parentData[0] + (index + 1) * sizeof(dir_ent_t),
           sizeof(dir_ent_t));
  }
  int newParentSize = parent.size - static_cast<int>(sizeof(dir_ent_t));
  int oldParentBlocks = blocksForSize(parent.size);
  int newParentBlocks = blocksForSize(newParentSize);
  parent.size = newParentSize;

  int childBlockCount = blocksForSize(child.size);
  for (int index = 0; index < childBlockCount; ++index) {
    int dataIndex = static_cast<int>(child.direct[index]) - super.data_region_addr;
    if (dataIndex >= 0 && dataIndex < super.num_data) {
      setBit(&dataBitmap[0], dataIndex, false);
    }
  }
  for (int index = newParentBlocks; index < oldParentBlocks; ++index) {
    int dataIndex = static_cast<int>(parent.direct[index]) - super.data_region_addr;
    if (dataIndex >= 0 && dataIndex < super.num_data) {
      setBit(&dataBitmap[0], dataIndex, false);
    }
  }
  for (int index = newParentBlocks; index < DIRECT_PTRS; ++index) {
    parent.direct[index] = static_cast<unsigned int>(-1);
  }

  setBit(&inodeBitmap[0], childNumber, false);
  initializeInode(&child, UFS_REGULAR_FILE);

  writeDataBlocks(this, parent, parentData, newParentBlocks);
  writeInodeBitmap(&super, &inodeBitmap[0]);
  writeDataBitmap(&super, &dataBitmap[0]);
  writeInodeRegion(&super, &inodes[0]);
  return 0;
}
