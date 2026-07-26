#include <arrow-adbc/adbc.h>

#include "driver/framework/connection.h"
#include "driver/framework/database.h"
#include "driver/framework/statement.h"

#include "nanoarrow/nanoarrow.hpp"
#include "nanoarrow/nanoarrow_ipc.hpp"

#include <nlohmann/json.hpp>
#include <nostromodb_shared.h>

#include <cstring>
#include <iostream>
#include <unordered_map>

using adbc::driver::Option;
using adbc::driver::Result;
using adbc::driver::Status;

namespace {

ArrowType NostromoTypeToArrow(std::string_view value_type)
{
    if (value_type == "Bool")
        return NANOARROW_TYPE_BOOL;
    if (value_type == "Int")
        return NANOARROW_TYPE_INT64;
    if (value_type == "UInt")
        return NANOARROW_TYPE_UINT64;
    if (value_type == "Double")
        return NANOARROW_TYPE_DOUBLE;
    if (value_type == "Str")
        return NANOARROW_TYPE_STRING;
    if (value_type == "Bin")
        return NANOARROW_TYPE_BINARY;
    if (value_type == "JSON")
        return NANOARROW_TYPE_STRING;
    return NANOARROW_TYPE_NA;
}

ArrowErrorCode AppendJsonValue(ArrowArray* array, std::string_view value_type,
    const nlohmann::json& value)
{
    if (value.is_null()) {
        return ArrowArrayAppendNull(array, 1);
    }
    if (value_type == "Bool") {
        return ArrowArrayAppendInt(array, value.get<bool>() ? 1 : 0);
    }
    if (value_type == "Int") {
        return ArrowArrayAppendInt(array, value.get<int64_t>());
    }
    if (value_type == "UInt") {
        return ArrowArrayAppendUInt(array, value.get<uint64_t>());
    }
    if (value_type == "Double") {
        return ArrowArrayAppendDouble(array, value.get<double>());
    }
    if (value_type == "Bin") {
        const std::string& bytes = value.get_ref<const std::string&>();
        ArrowBufferView view;
        view.data.as_char = bytes.data();
        view.size_bytes = static_cast<int64_t>(bytes.size());
        return ArrowArrayAppendBytes(array, view);
    }
    if (value_type == "JSON") {
        // dump() must produce an owned string; there is no view into a json document's
        // serialized form since it doesn't exist until dump() builds it.
        std::string text = value.dump();
        ArrowStringView view { text.data(), static_cast<int64_t>(text.size()) };
        return ArrowArrayAppendString(array, view);
    }
    const std::string& text = value.get_ref<const std::string&>();
    ArrowStringView view { text.data(), static_cast<int64_t>(text.size()) };
    return ArrowArrayAppendString(array, view);
}

// Per-statement state accumulated across set_schema/column_chunk/finished,
// used to build the final result batch for the last executed statement.
struct StmtResult {
    nanoarrow::UniqueSchema schema;
    nanoarrow::UniqueArray array;
    std::vector<std::string_view> value_types;
};

template <typename T>
struct ForwardRS final : nostromodb::ResultSetExternal {
    T& _fwd;
    ForwardRS(T& fwd)
        : _fwd(fwd)
    {
    }

    void on_error(std::optional<size_t> stmt_id, std::string_view code, std::string message) override
    {
        _fwd.on_error(std::move(stmt_id), std::move(code), std::move(message));
    }
    void set_schema(size_t stmt_id, std::string_view type, Schema schema, SchemaTypes schema_types) override
    {
        _fwd.set_schema(stmt_id, std::move(type), std::move(schema), std::move(schema_types));
    }
    void explain(size_t stmt_id, std::string_view plan_type, const std::string& plan_str) override
    {
        _fwd.explain(stmt_id, std::move(plan_type), std::move(plan_str));
    }
    void column_chunk(size_t stmt_id, size_t col_id, size_t offset, std::vector<nlohmann::json> chunk) override
    {
        _fwd.column_chunk(stmt_id, col_id, offset, std::move(chunk));
    }
    void row_ids_chunk(size_t stmt_id, size_t offset, std::vector<uint64_t> chunk) override
    {
        _fwd.row_ids_chunk(stmt_id, offset, std::move(chunk));
    }
    void finished(size_t stmt_id, size_t num_selected, bool has_error) override
    {
        _fwd.finished(stmt_id, num_selected, has_error);
    }
};
class NostromoDb {
    std::mutex _mutex;
    std::unique_ptr<nostromodb::DbManager> _mgr;
    std::string _last_error;
    std::unordered_map<size_t, StmtResult> _results;
    std::optional<size_t> _last_stmt_id;

public:
    NostromoDb(std::optional<std::filesystem::path> db_path)
    {
        _mgr = std::make_unique<nostromodb::DbManager>(db_path, std::make_unique<ForwardRS<NostromoDb>>(*this));
    }
    const std::string& last_error() const { return _last_error; }
    bool run_statements(std::string stmts, ArrowArrayStream* stream)
    {
        std::lock_guard<std::mutex> guard(_mutex);
        _results.clear();
        _last_stmt_id.reset();
        _last_error.clear();

        auto success = _mgr->run_statements(std::move(stmts));
        if (!success) {
            // process error
        }
        if (stream) {
            export_last_result(stream);
        }
        return success;
    }
    void on_error(std::optional<size_t> stmt_id, std::string_view code, std::string message)
    {
        _last_error = std::format("Error: {}, {}.", code, message);
    }
    void set_schema(size_t stmt_id, std::string_view type, nostromodb::ResultSetExternal::Schema schema, nostromodb::ResultSetExternal::SchemaTypes schema_types)
    {
        StmtResult result;
        ArrowSchemaInit(result.schema.get());
        if (int code = ArrowSchemaSetTypeStruct(result.schema.get(), static_cast<int64_t>(schema.size()));
            code != NANOARROW_OK) {
            on_error(stmt_id, "arrow_schema",
                std::format("failed to allocate struct ArrowSchema: {}", std::strerror(code)));
            return;
        }
        for (size_t i = 0; i < schema.size(); i++) {
            int code = ArrowSchemaSetType(result.schema->children[i], NostromoTypeToArrow(schema_types.at(i)));
            if (code == NANOARROW_OK) {
                code = ArrowSchemaSetName(result.schema->children[i], schema.at(i).c_str());
            }
            if (code != NANOARROW_OK) {
                on_error(stmt_id, "arrow_schema",
                    std::format("failed to set column '{}': {}", schema.at(i), std::strerror(code)));
                return;
            }
        }

        ArrowError arrow_error {};
        if (int code = ArrowArrayInitFromSchema(result.array.get(), result.schema.get(), &arrow_error);
            code != NANOARROW_OK) {
            on_error(stmt_id, "arrow_array",
                std::format("failed to initialize ArrowArray: {}", arrow_error.message));
            return;
        }
        if (int code = ArrowArrayStartAppending(result.array.get()); code != NANOARROW_OK) {
            on_error(stmt_id, "arrow_array",
                std::format("failed to start appending: {}", std::strerror(code)));
            return;
        }

        result.value_types = std::move(schema_types);
        _results[stmt_id] = std::move(result);
    }
    void explain(size_t stmt_id, std::string_view plan_type, const std::string& plan_str)
    {
        std::println(std::cout, "Statement {} {} explain:\n{}", stmt_id, plan_type, plan_str);
    }
    void column_chunk(size_t stmt_id, size_t col_id, size_t offset, std::vector<nlohmann::json> chunk)
    {
        auto it = _results.find(stmt_id);
        if (it == _results.end()) {
            return;
        }
        StmtResult& result = it->second;
        if (col_id >= result.value_types.size()) {
            on_error(stmt_id, "arrow_array", std::format("column chunk for unknown column {}", col_id));
            return;
        }

        ArrowArray* column = result.array->children[col_id];
        if (static_cast<size_t>(column->length) != offset) {
            on_error(stmt_id, "arrow_array",
                std::format("column {} chunk offset {} does not match expected offset {}", col_id,
                    offset, column->length));
            return;
        }

        std::string_view value_type = result.value_types.at(col_id);
        for (const auto& value : chunk) {
            int code;
            try {
                code = AppendJsonValue(column, value_type, value);
            } catch (const nlohmann::json::exception& e) {
                on_error(stmt_id, "arrow_array",
                    std::format("failed to convert value for column {}: {}", col_id, e.what()));
                return;
            }
            if (code != NANOARROW_OK) {
                on_error(stmt_id, "arrow_array",
                    std::format("failed to append value for column {}: {}", col_id, std::strerror(code)));
                return;
            }
        }
    }
    void row_ids_chunk(size_t stmt_id, size_t offset, std::vector<uint64_t> chunk)
    {
        std::println(std::cout, "Statement {}: received row_id at offset {}:\n{}", stmt_id, offset, to_string(nlohmann::json(chunk)));
    }
    void finished(size_t stmt_id, size_t num_selected, bool has_error)
    {
        auto it = _results.find(stmt_id);
        if (it == _results.end() || has_error) {
            return;
        }
        StmtResult& result = it->second;
        ArrowError arrow_error {};
        for (int64_t i = 0; i < result.array->n_children; i++) {
            if (ArrowArrayFinishBuildingDefault(result.array->children[i], &arrow_error) != NANOARROW_OK) {
                on_error(stmt_id, "arrow_array",
                    std::format("failed to finish column {}: {}", i, arrow_error.message));
                return;
            }
        }
        result.array->length = static_cast<int64_t>(num_selected);
        _last_stmt_id = stmt_id;
    }

private:
    void export_last_result(ArrowArrayStream* stream)
    {
        auto it = _last_stmt_id ? _results.find(*_last_stmt_id) : _results.end();
        if (it == _results.end()) {
            nanoarrow::UniqueSchema empty_schema;
            ArrowSchemaInit(empty_schema.get());
            if (ArrowSchemaSetTypeStruct(empty_schema.get(), 0) != NANOARROW_OK) {
                on_error(_last_stmt_id, "arrow_array_stream", "failed to build empty result schema");
                return;
            }
            nanoarrow::EmptyArrayStream(empty_schema.get()).ToArrayStream(stream);
            return;
        }

        if (ArrowBasicArrayStreamInit(stream, it->second.schema.get(), 1) != NANOARROW_OK) {
            on_error(_last_stmt_id, "arrow_array_stream", "failed to initialize result stream");
            return;
        }
        ArrowBasicArrayStreamSetArray(stream, 0, it->second.array.get());
    }
};
class DriverNostromoDatabase : public adbc::driver::Database<DriverNostromoDatabase> {
public:
    constexpr static std::string_view kErrorPrefix = "[NostromoDB]";

    Status SetOptionImpl(std::string_view key, Option value) override
    {
        // Handle and validate options implemented by this driver
        if (key == "db_path") {
            std::string_view path;
            UNWRAP_RESULT(path, value.AsString());

            _db_path = path;
            return adbc::driver::status::Ok();
        }

        // Defer to the base implementation to handle state managed by the base
        // class (and error for all other options).
        return Base::SetOptionImpl(key, value);
    }

    Result<Option> GetOption(std::string_view key) override
    {
        // Return the value of options implemented by this driver
        if (key == "db_path") {
            return _db_path.has_value() ? Option(_db_path.value()) : Option();
        }

        // Defer to the base implementation to handle state managed by the base
        // class (and error for all other options).
        return Base::GetOption(key);
    }

    Status InitImpl() override
    {

        _mgr = std::make_unique<NostromoDb>(_db_path);
        return Base::InitImpl();
    }

    auto mgr()
    {
        return _mgr.get();
    }

    std::unique_ptr<NostromoDb> _mgr;
    std::optional<std::filesystem::path> _db_path;
};

class DriverNostromoConnection : public adbc::driver::Connection<DriverNostromoConnection> {
public:
    constexpr static std::string_view kErrorPrefix = "[NostromoDB]";

    Status InitImpl(void* parent)
    {
        auto& database = *reinterpret_cast<DriverNostromoDatabase*>(parent);
        _mgr = database.mgr();
        return Base::InitImpl(parent);
    }

    auto mgr()
    {
        return _mgr;
    }

    NostromoDb* _mgr { nullptr };
};

class DriverNostromoStatement : public adbc::driver::Statement<DriverNostromoStatement> {
public:
    constexpr static std::string_view kErrorPrefix = "[NostromoDB]";

    Status InitImpl(void* parent)
    {
        auto& connection = *reinterpret_cast<DriverNostromoConnection*>(parent);
        _mgr = connection.mgr();
        return Base::InitImpl(parent);
    }

    auto mgr()
    {
        return _mgr;
    }

    Result<int64_t> ExecuteQueryImpl(QueryState& state, ArrowArrayStream* stream)
    {
        auto success = mgr()->run_statements(state.query, stream);

        if (!success) {
            return adbc::driver::status::InvalidArgument(mgr()->last_error());
        }

        return -1;
    }

    Result<int64_t> ExecuteQueryImpl(PreparedState& state, ArrowArrayStream* stream)
    {
        QueryState query_state { state.query };
        return ExecuteQueryImpl(query_state, stream);
    }

    NostromoDb* _mgr { nullptr };
};
}

extern "C" AdbcStatusCode AdbcDriverNostromoInit(int version, void* raw_driver,
    AdbcError* error)
{
    using ExampleDriver = adbc::driver::Driver<DriverNostromoDatabase, DriverNostromoConnection,
        DriverNostromoStatement>;
    return ExampleDriver::Init(version, raw_driver, error);
}

int main()
{
    return 1;
}
