#include <iostream>
#include <string>
#include <algorithm>
#include <cstring>

#include "LocalFileSystem.h"
#include "Disk.h"
#include "ufs.h"

using namespace std;


int main(int argc, char *argv[]) {
  if (argc != 2) {
    cerr << argv[0] << ": diskImageFile" << endl;
    return 1;
  }

  Disk *disk = new Disk(argv[1], UFS_BLOCK_SIZE);
  LocalFileSystem *fileSystem = new LocalFileSystem(disk);

  super_t super;
  fileSystem->readSuperBlock(&super);
  vector<unsigned char> inodeBitmap(super.inode_bitmap_len * UFS_BLOCK_SIZE);
  vector<unsigned char> dataBitmap(super.data_bitmap_len * UFS_BLOCK_SIZE);
  fileSystem->readInodeBitmap(&super, &inodeBitmap[0]);
  fileSystem->readDataBitmap(&super, &dataBitmap[0]);

  cout << "Super" << endl;
  cout << "inode_region_addr " << super.inode_region_addr << endl;
  cout << "inode_region_len " << super.inode_region_len << endl;
  cout << "num_inodes " << super.num_inodes << endl;
  cout << "data_region_addr " << super.data_region_addr << endl;
  cout << "data_region_len " << super.data_region_len << endl;
  cout << "num_data " << super.num_data << endl;
  cout << endl;

  cout << "Inode bitmap" << endl;
  // print bytes containing inode bits, not unused bitmap-block padding
  int inodeBytes = (super.num_inodes + 7) / 8;
  for (int index = 0; index < inodeBytes; ++index) {
    cout << static_cast<unsigned int>(inodeBitmap[index]) << " ";
  }
  cout << endl << endl;

  cout << "Data bitmap" << endl;
  int dataBytes = (super.num_data + 7) / 8;
  for (int index = 0; index < dataBytes; ++index) {
    cout << static_cast<unsigned int>(dataBitmap[index]) << " ";
  }
  cout << endl;

  return 0;
}
