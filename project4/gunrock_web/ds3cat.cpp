#include <iostream>
#include <string>
#include <algorithm>
#include <cstring>
#include <climits>
#include <cstdlib>
#include <stdexcept>
#include <vector>

#include "LocalFileSystem.h"
#include "Disk.h"
#include "ufs.h"

using namespace std;


int main(int argc, char *argv[]) {
  if (argc != 3) {
    cerr << argv[0] << ": diskImageFile inodeNumber" << endl;
    return 1;
  }

  Disk *disk = new Disk(argv[1], UFS_BLOCK_SIZE);
  LocalFileSystem *fileSystem = new LocalFileSystem(disk);
  char *end = NULL;
  long parsedInode = strtol(argv[2], &end, 10);
  if (end == argv[2] || *end != '\0' || parsedInode < INT_MIN ||
      parsedInode > INT_MAX) {
    cerr << "Error reading file" << endl;
    return 1;
  }
  int inodeNumber = static_cast<int>(parsedInode);

  inode_t inode;
  if (fileSystem->stat(inodeNumber, &inode) < 0 ||
      inode.type != UFS_REGULAR_FILE || inode.size < 0 ||
      inode.size > MAX_FILE_SIZE) {
    cerr << "Error reading file" << endl;
    return 1;
  }

  vector<unsigned char> contents(max(1, inode.size));
  int bytesRead = fileSystem->read(inodeNumber, &contents[0], inode.size);
  if (bytesRead < 0 || bytesRead != inode.size) {
    cerr << "Error reading file" << endl;
    return 1;
  }

  int blockCount = inode.size / UFS_BLOCK_SIZE;
  if (inode.size % UFS_BLOCK_SIZE != 0) {
    ++blockCount;
  }
  cout << "File blocks" << endl;
  for (int index = 0; index < blockCount; ++index) {
    cout << inode.direct[index] << endl;
  }
  cout << endl << "File data" << endl;
  if (bytesRead > 0) {
    cout.write(reinterpret_cast<const char *>(&contents[0]), bytesRead);
  }
  return 0;
}
