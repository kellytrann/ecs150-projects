#include <iostream>
#include <string>
#include <vector>
#include <climits>
#include <cstdlib>

#include "LocalFileSystem.h"
#include "Disk.h"
#include "ufs.h"

using namespace std;

int main(int argc, char *argv[]) {
  if (argc != 4) {
    cerr << argv[0] << ": diskImageFile parentInode directory" << endl;
    cerr << "For example:" << endl;
    cerr << "    $ " << argv[0] << " a.img 0 a" << endl;
    return 1;
  }

  Disk *disk = new Disk(argv[1], UFS_BLOCK_SIZE);
  LocalFileSystem *fileSystem = new LocalFileSystem(disk);
  char *end = NULL;
  long parsedParent = strtol(argv[2], &end, 10);
  if (end == argv[2] || *end != '\0' || parsedParent < INT_MIN ||
      parsedParent > INT_MAX) {
    cerr << "Error creating directory" << endl;
    return 1;
  }
  int parentInode = static_cast<int>(parsedParent);

  string directory(argv[3]);
  // keep duplicate-name and allocation rules centralized in LocalFileSystem
  if (fileSystem->create(parentInode, UFS_DIRECTORY, directory) < 0) {
    cerr << "Error creating directory" << endl;
    return 1;
  }
  return 0;
}
