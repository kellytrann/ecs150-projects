#include <iostream>
#include <string>
#include <fstream>
#include <iterator>
#include <climits>
#include <cstdlib>

#include <fcntl.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

#include "LocalFileSystem.h"
#include "Disk.h"
#include "ufs.h"

using namespace std;

int main(int argc, char *argv[]) {
  if (argc != 4) {
    cerr << argv[0] << ": diskImageFile src_file dst_inode" << endl;
    cerr << "For example:" << endl;
    cerr << "    $ " << argv[0] << " tests/disk_images/a.img dthread.cpp 3" << endl;
    return 1;
  }

  Disk *disk = new Disk(argv[1], UFS_BLOCK_SIZE);
  LocalFileSystem *fileSystem = new LocalFileSystem(disk);
  string srcFile = string(argv[2]);
  char *end = NULL;
  long parsedInode = strtol(argv[3], &end, 10);
  if (end == argv[3] || *end != '\0' || parsedInode < INT_MIN ||
      parsedInode > INT_MAX) {
    cerr << "Could not write to dst_file" << endl;
    return 1;
  }
  int dstInode = static_cast<int>(parsedInode);

  // binary mode preserves every source byte, including NULs and line endings
  ifstream source(srcFile, ios::in | ios::binary);
  if (!source) {
    cerr << "Could not read from src_file" << endl;
    return 1;
  }
  string contents((istreambuf_iterator<char>(source)),
                  istreambuf_iterator<char>());
  if (source.bad()) {
    cerr << "Could not read from src_file" << endl;
    return 1;
  }
  if (contents.size() > static_cast<size_t>(MAX_FILE_SIZE)) {
    cerr << "Could not write to dst_file" << endl;
    return 1;
  }

  int bytesWritten = fileSystem->write(dstInode, contents.data(),
                                       static_cast<int>(contents.size()));
  // LocalFileSystem defines a short write as success when storage is exhausted.
  if (bytesWritten < 0) {
    cerr << "Could not write to dst_file" << endl;
    return 1;
  }
  return 0;
}
