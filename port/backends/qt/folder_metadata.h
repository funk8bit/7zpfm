// ZpfFolderModel's provider metadata columns, for the model's parts that read
// them (folder_columns.cpp, folder_navigation.cpp).
#pragma once
#include "folder_model.h"
#include "metadata/zpfm_metadata.h"

// A schema and its caption pointers have the same lifetime as the retained provider.
// Prepare before replacing a view so enumeration failures leave navigation intact.
struct ZpfFolderModel::MetadataColumns {
  ZpfMetadata *handle = nullptr;
  void (*close)(ZpfMetadata *) = nullptr;
  QVector<ZpfColumn> catalog, defaults;
  ZpfColumnTable catalogTable{}, defaultTable{};
  ~MetadataColumns() {
    if (handle)
      close(handle);
  }
};
