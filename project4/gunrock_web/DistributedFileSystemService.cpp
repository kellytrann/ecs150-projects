#include <algorithm>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "DistributedFileSystemService.h"
#include "ClientError.h"
#include "ufs.h"

using namespace std;

namespace {

vector<string> pathComponents(HTTPRequest *request) {
  const string prefix = "/ds3/";
  string path = request->getPath();
  if (path.compare(0, prefix.size(), prefix) != 0) {
    throw ClientError::badRequest();
  }

  // remove service prefix before interpreting remaining path as names
  vector<string> components;
  string component;
  string relative = path.substr(prefix.size());
  for (size_t index = 0; index < relative.size(); ++index) {
    char character = relative[index];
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
  return components;
}

void validateComponents(const vector<string> &components) {
  for (size_t index = 0; index < components.size(); ++index) {
    const string &component = components[index];
    if (component.empty() || component.size() >= DIR_ENT_NAME_SIZE) {
      throw ClientError::badRequest();
    }
  }
}

void throwFilesystemError(int error) {
  if (error == -ENOTFOUND) {
    throw ClientError::notFound();
  }
  if (error == -ENOTENOUGHSPACE) {
    throw ClientError::insufficientStorage();
  }
  throw ClientError::badRequest();
}

int lookupOrThrow(LocalFileSystem *fileSystem, int parent,
                  const string &name) {
  int result = fileSystem->lookup(parent, name);
  if (result < 0) {
    throwFilesystemError(result);
  }
  return result;
}

inode_t statOrThrow(LocalFileSystem *fileSystem, int inodeNumber) {
  inode_t inode;
  int result = fileSystem->stat(inodeNumber, &inode);
  if (result < 0) {
    throwFilesystemError(result);
  }
  return inode;
}

int resolvePath(LocalFileSystem *fileSystem,
                const vector<string> &components,
                size_t componentCount) {
  int inodeNumber = UFS_ROOT_DIRECTORY_INODE_NUMBER;
  for (size_t index = 0; index < componentCount; ++index) {
    inodeNumber = lookupOrThrow(fileSystem, inodeNumber, components[index]);
    inode_t inode = statOrThrow(fileSystem, inodeNumber);
    if (index + 1 < componentCount && inode.type != UFS_DIRECTORY) {
      throw ClientError::notFound();
    }
  }
  return inodeNumber;
}

struct DirectoryItem {
  string name;
  bool isDirectory;
};

struct DirectoryItemLess {
  bool operator()(const DirectoryItem &left,
                  const DirectoryItem &right) const {
    return left.name < right.name;
  }
};

string fixedName(const dir_ent_t &entry) {
  size_t length = 0;
  while (length < DIR_ENT_NAME_SIZE && entry.name[length] != '\0') {
    ++length;
  }
  return string(entry.name, length);
}

string directoryBody(LocalFileSystem *fileSystem, int inodeNumber,
                     const inode_t &directory) {
  if (directory.size < 0 || directory.size > MAX_FILE_SIZE ||
      directory.size % static_cast<int>(sizeof(dir_ent_t)) != 0) {
    throw ClientError::badRequest();
  }

  vector<unsigned char> raw(max(1, directory.size));
  int bytesRead = fileSystem->read(inodeNumber, &raw[0], directory.size);
  if (bytesRead < 0 || bytesRead % static_cast<int>(sizeof(dir_ent_t)) != 0) {
    throw ClientError::badRequest();
  }

  // keep sort key sepearate from rendered slash on directory namess
  vector<DirectoryItem> items;
  int entryCount = bytesRead / sizeof(dir_ent_t);
  for (int index = 0; index < entryCount; ++index) {
    dir_ent_t entry;
    memcpy(&entry, &raw[0] + index * sizeof(dir_ent_t), sizeof(entry));
    if (entry.inum < 0) {
      continue;
    }
    string name = fixedName(entry);
    if (name == "." || name == "..") {
      continue;
    }
    inode_t child = statOrThrow(fileSystem, entry.inum);
    if (child.type != UFS_DIRECTORY && child.type != UFS_REGULAR_FILE) {
      throw ClientError::badRequest();
    }
    DirectoryItem item;
    item.name = name;
    item.isDirectory = child.type == UFS_DIRECTORY;
    items.push_back(item);
  }

  sort(items.begin(), items.end(), DirectoryItemLess());

  string body;
  for (size_t index = 0; index < items.size(); ++index) {
    const DirectoryItem &item = items[index];
    body += item.name;
    if (item.isDirectory) {
      body += "/";
    }
    body += "\n";
  }
  return body;
}

int createDirectoryOrThrow(LocalFileSystem *fileSystem, int parent,
                           const string &name) {
  int result = fileSystem->create(parent, UFS_DIRECTORY, name);
  if (result == -ENOTENOUGHSPACE) {
    throw ClientError::insufficientStorage();
  }
  if (result == -EINVALIDTYPE) {
    throw ClientError::conflict();
  }
  if (result < 0) {
    throw ClientError::badRequest();
  }
  return result;
}

}  // namespace

DistributedFileSystemService::DistributedFileSystemService(string diskFile)
    : HttpService("/ds3/") {
  this->fileSystem = new LocalFileSystem(new Disk(diskFile, UFS_BLOCK_SIZE));
}

void DistributedFileSystemService::get(HTTPRequest *request,
                                       HTTPResponse *response) {
  vector<string> components = pathComponents(request);
  validateComponents(components);
  int inodeNumber = resolvePath(fileSystem, components, components.size());
  inode_t inode = statOrThrow(fileSystem, inodeNumber);

  if (inode.type == UFS_DIRECTORY) {
    response->setBody(directoryBody(fileSystem, inodeNumber, inode));
    return;
  }
  if (inode.type != UFS_REGULAR_FILE || inode.size < 0 ||
      inode.size > MAX_FILE_SIZE) {
    throw ClientError::badRequest();
  }

  vector<unsigned char> contents(max(1, inode.size));
  int bytesRead = fileSystem->read(inodeNumber, &contents[0], inode.size);
  if (bytesRead < 0 || bytesRead != inode.size) {
    throw ClientError::badRequest();
  }
  if (bytesRead == 0) {
    response->setBody("");
  } else {
    response->setBody(string(reinterpret_cast<const char *>(&contents[0]),
                             bytesRead));
  }
}

void DistributedFileSystemService::put(HTTPRequest *request,
                                       HTTPResponse *response) {
  (void)response;
  vector<string> components = pathComponents(request);
  validateComponents(components);
  if (components.empty()) {
    throw ClientError::badRequest();
  }

  string body = request->getBody();
  if (body.size() > static_cast<size_t>(MAX_FILE_SIZE)) {
    throw ClientError::badRequest();
  }

  // A PUT can create several parent directories; rollback them all on failure
  Disk *disk = fileSystem->disk;
  disk->beginTransaction();
  try {
    int parent = UFS_ROOT_DIRECTORY_INODE_NUMBER;
    for (size_t index = 0; index + 1 < components.size(); ++index) {
      int child = fileSystem->lookup(parent, components[index]);
      if (child == -ENOTFOUND) {
        int created = createDirectoryOrThrow(fileSystem, parent,
                                             components[index]);
        child = created;
      } else if (child < 0) {
        throwFilesystemError(child);
      }

      inode_t childInode = statOrThrow(fileSystem, child);
      if (childInode.type != UFS_DIRECTORY) {
        throw ClientError::conflict();
      }
      parent = child;
    }

    const string &fileName = components.back();
    int fileInodeNumber = fileSystem->lookup(parent, fileName);
    if (fileInodeNumber == -ENOTFOUND) {
      fileInodeNumber = fileSystem->create(parent, UFS_REGULAR_FILE, fileName);
      if (fileInodeNumber == -ENOTENOUGHSPACE) {
        throw ClientError::insufficientStorage();
      }
      if (fileInodeNumber == -EINVALIDTYPE) {
        throw ClientError::conflict();
      }
      if (fileInodeNumber < 0) {
        throw ClientError::badRequest();
      }
    } else if (fileInodeNumber < 0) {
      throwFilesystemError(fileInodeNumber);
    }

    inode_t destination = statOrThrow(fileSystem, fileInodeNumber);
    if (destination.type != UFS_REGULAR_FILE) {
      // The specified conflict case is a file blocking an implicit parent dir.
      throw ClientError::badRequest();
    }
    int bytesWritten = fileSystem->write(fileInodeNumber, body.data(),
                                         static_cast<int>(body.size()));
    if (bytesWritten == -ENOTENOUGHSPACE ||
        (bytesWritten >= 0 && static_cast<size_t>(bytesWritten) < body.size())) {
      throw ClientError::insufficientStorage();
    }
    if (bytesWritten < 0) {
      throwFilesystemError(bytesWritten);
    }
    disk->commit();
  } catch (...) {
    disk->rollback();
    throw;
  }
}

void DistributedFileSystemService::del(HTTPRequest *request,
                                       HTTPResponse *response) {
  (void)response;
  vector<string> components = pathComponents(request);
  validateComponents(components);
  if (components.empty()) {
    throw ClientError::badRequest();
  }

  // resolve first so a missing target can be reported before starting a write txn
  int parent = resolvePath(fileSystem, components, components.size() - 1);
  inode_t parentInode = statOrThrow(fileSystem, parent);
  if (parentInode.type != UFS_DIRECTORY) {
    throw ClientError::notFound();
  }
  int existing = fileSystem->lookup(parent, components.back());
  if (existing == -ENOTFOUND) {
    throw ClientError::notFound();
  }
  if (existing < 0) {
    throwFilesystemError(existing);
  }

  Disk *disk = fileSystem->disk;
  disk->beginTransaction();
  try {
    int result = fileSystem->unlink(parent, components.back());
    if (result < 0) {
      throwFilesystemError(result);
    }
    disk->commit();
  } catch (...) {
    disk->rollback();
    throw;
  }
}
