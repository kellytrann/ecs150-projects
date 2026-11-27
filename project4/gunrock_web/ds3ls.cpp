#include <iostream>
#include <string>
#include <vector>
#include <algorithm>
#include <cstring>

#include "StringUtils.h"
#include "LocalFileSystem.h"
#include "Disk.h"
#include "ufs.h"

using namespace std;

bool compareByName(const dir_ent_t& a, const dir_ent_t& b) {
    return std::strcmp(a.name, b.name) < 0;
}

int main(int argc, char *argv[]) {
  if (argc != 3) {
    cerr << argv[0] << ": diskImageFile directory" << endl;
    cerr << "For example:" << endl;
    cerr << "    $ " << argv[0] << " tests/disk_images/a.img /a/b" << endl;
    return 1;
  }

  Disk *disk = new Disk(argv[1], UFS_BLOCK_SIZE);
  LocalFileSystem *fileSystem = new LocalFileSystem(disk);
  string path(argv[2]);
  vector<string> components;
  string component;
  for (size_t characterIndex = 0; characterIndex < path.size();
       ++characterIndex) {
    char character = path[characterIndex];
    if (character == '/') {
      if (!component.empty()) {
        components.push_back(component);
        component.clear();
      }
    } else {
      component.push_back(character);
    }
  }
  if (!component.empty()) {
    components.push_back(component);
  }

  // disk-image paths are resolved from the root inode
  int inodeNumber = UFS_ROOT_DIRECTORY_INODE_NUMBER;
  for (size_t index = 0; index < components.size(); ++index) {
    inodeNumber = fileSystem->lookup(inodeNumber, components[index]);
    if (inodeNumber < 0) {
      cerr << "Directory not found" << endl;
      return 1;
    }
    inode_t current;
    if (fileSystem->stat(inodeNumber, &current) < 0 ||
        (index + 1 < components.size() && current.type != UFS_DIRECTORY)) {
      cerr << "Directory not found" << endl;
      return 1;
    }
  }

  inode_t target;
  if (fileSystem->stat(inodeNumber, &target) < 0) {
    cerr << "Directory not found" << endl;
    return 1;
  }

  if (target.type == UFS_REGULAR_FILE) {
    string name = components.empty() ? path : components.back();
    cout << inodeNumber << "\t" << name << endl;
    return 0;
  }
  if (target.type != UFS_DIRECTORY || target.size < 0 ||
      target.size % static_cast<int>(sizeof(dir_ent_t)) != 0) {
    cerr << "Directory not found" << endl;
    return 1;
  }

  vector<unsigned char> raw(max(1, target.size));
  int bytesRead = fileSystem->read(inodeNumber, &raw[0], target.size);
  if (bytesRead < 0 || bytesRead % static_cast<int>(sizeof(dir_ent_t)) != 0) {
    cerr << "Directory not found" << endl;
    return 1;
  }

  vector<dir_ent_t> entries(bytesRead / sizeof(dir_ent_t));
  if (!entries.empty()) {
    memcpy(&entries[0], &raw[0], bytesRead);
  }
  sort(entries.begin(), entries.end(), compareByName);
  for (size_t entryIndex = 0; entryIndex < entries.size(); ++entryIndex) {
    const dir_ent_t &entry = entries[entryIndex];
    if (entry.inum >= 0) {
      size_t nameLength = 0;
      while (nameLength < DIR_ENT_NAME_SIZE && entry.name[nameLength] != '\0') {
        ++nameLength;
      }
      cout << entry.inum << "\t" << string(entry.name, nameLength) << endl;
    }
  }

  return 0;
}
