#include <iostream>
#include <string>
#include <algorithm>
#include <cstring>
#include <climits>
#include <cstdlib>

#include "LocalFileSystem.h"
#include "Disk.h"
#include "ufs.h"

using namespace std;


int main(int argc, char *argv[]) {
  if (argc != 4) {
    cerr << argv[0] << ": diskImageFile parentInode entryName" << endl;
    return 1;
  }

  Disk *disk = new Disk(argv[1], UFS_BLOCK_SIZE);
  LocalFileSystem *fileSystem = new LocalFileSystem(disk);
  char *end = NULL;
  long parsedParent = strtol(argv[2], &end, 10);
  if (end == argv[2] || *end != '\0' || parsedParent < INT_MIN ||
      parsedParent > INT_MAX) {
    cerr << "Error removing entry" << endl;
    return 1;
  }
  int parentInode = static_cast<int>(parsedParent);

  string entryName(argv[3]);
  if (fileSystem->unlink(parentInode, entryName) < 0) {
    cerr << "Error removing entry" << endl;
    return 1;
  }
  return 0;
}
