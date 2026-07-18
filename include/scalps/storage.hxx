#pragma once

#include "scalps/definition.hxx"

#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace scalps {

inline constexpr int storage_schema_version = 1;

class StorageError : public std::runtime_error {
public:
    StorageError(int code, const std::string &message);

    // Returns SQLite's extended result code when one is available.
    int code() const noexcept { return code_; }
    // Returns the corresponding primary result code.
    int primary_code() const noexcept { return code_ & 0xff; }

private:
    int code_;
};

class StorageTransaction;

// Owns one SQLite connection to a scalps index. Opening an empty database
// creates the current schema; opening a non-empty database validates it.
class DefinitionStorage {
public:
    explicit DefinitionStorage(const std::filesystem::path &path);
    ~DefinitionStorage();

    DefinitionStorage(const DefinitionStorage &) = delete;
    DefinitionStorage &operator=(const DefinitionStorage &) = delete;
    DefinitionStorage(DefinitionStorage &&) noexcept;
    DefinitionStorage &operator=(DefinitionStorage &&) noexcept;

    StorageTransaction begin_transaction();
    void insert(const DefinitionRecord &record);
    std::vector<DefinitionRecord> definitions() const;
    int schema_version() const;

private:
    class Implementation;
    std::shared_ptr<Implementation> implementation_;

    friend class StorageTransaction;
};

// Rolls its transaction back unless commit() completes successfully.
class StorageTransaction {
public:
    ~StorageTransaction();

    StorageTransaction(const StorageTransaction &) = delete;
    StorageTransaction &operator=(const StorageTransaction &) = delete;
    StorageTransaction(StorageTransaction &&other) noexcept;
    StorageTransaction &operator=(StorageTransaction &&other) noexcept;

    void commit();

private:
    explicit StorageTransaction(
        std::shared_ptr<DefinitionStorage::Implementation> storage);

    std::shared_ptr<DefinitionStorage::Implementation> storage_;
    bool active_ = false;

    friend class DefinitionStorage;
};

} // namespace scalps
