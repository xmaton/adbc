#include <arrow-adbc/adbc.h>

#include "driver/framework/connection.h"
#include "driver/framework/database.h"
#include "driver/framework/statement.h"

#include "nanoarrow/nanoarrow.hpp"
#include "nanoarrow/nanoarrow_ipc.hpp"

#include <nlohmann/json.hpp>
#include <nostromodb_shared.h>

#include <iostream>

using adbc::driver::Option;
using adbc::driver::Result;
using adbc::driver::Status;

namespace {

struct RS : nostromodb::ResultSetExternal {
    void on_error(std::optional<size_t> stmt_id, std::string_view code, std::string message) override {
        std::println(std::cout, "Error: {}, {}.", code, message);
    }

    void set_schema(size_t stmt_id, std::string_view type, Schema schema, SchemaTypes schema_types) override {
        std::string schema_str;
        for (size_t i = 0; i < schema.size(); i++) {
            schema_str += std::format("{}:{}", schema.at(i), schema_types.at(i));
        }
        std::println(std::cout, "\nSchema for statement: {}/{}:\n{}", stmt_id, type, schema_str);
    }

    void explain(size_t stmt_id, std::string_view plan_type, const std::string &plan_str) override {
        std::println(std::cout, "Statement {} {} explain:\n{}", stmt_id, plan_type, plan_str);
    }

    void column_chunk(size_t stmt_id, size_t col_id, size_t offset, std::vector<nlohmann::json> chunk) override {
        std::println(std::cout, "Statement {}: received column chunk for column {} at offset {}:\n{}", stmt_id, col_id, offset, to_string(nlohmann::json(chunk)));
    }

    void row_ids_chunk(size_t stmt_id, size_t offset, std::vector<uint64_t> chunk) override {
        std::println(std::cout, "Statement {}: received row_id at offset {}:\n{}", stmt_id, offset, to_string(nlohmann::json(chunk)));
    }

    void finished(size_t stmt_id, size_t num_selected, bool has_error) override {
        std::println(std::cout, "Statement {} finished.", stmt_id);
    }
};

class DriverNostromoDatabase : public adbc::driver::Database<DriverNostromoDatabase> {
public:
  constexpr static std::string_view kErrorPrefix = "[NostromoDB]";

  Status SetOptionImpl(std::string_view key, Option value) override {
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

    Result<Option> GetOption(std::string_view key) override {
    // Return the value of options implemented by this driver
    if (key == "db_path") {
      return _db_path.has_value() ? Option(_db_path.value()) : Option();
    }

    // Defer to the base implementation to handle state managed by the base
    // class (and error for all other options).
    return Base::GetOption(key);
  }

  Status InitImpl() override {

    _mgr = std::make_unique<nostromodb::DbManager>(_db_path, std::make_unique<RS>());
    return Base::InitImpl();
  }

  auto mgr() {
    return _mgr.get();
  }

  std::unique_ptr<nostromodb::DbManager> _mgr;
  std::optional<std::filesystem::path> _db_path;
};

class DriverNostromoConnection : public adbc::driver::Connection<DriverNostromoConnection> {
public:
  constexpr static std::string_view kErrorPrefix = "[NostromoDB]";

  Status InitImpl(void* parent) {
    auto& database = *reinterpret_cast<DriverNostromoDatabase*>(parent);
    _mgr = database.mgr();
    return Base::InitImpl(parent);
  }

  auto mgr() {
    return _mgr;
  }

  nostromodb::DbManager* _mgr{nullptr};
};

class DriverNostromoStatement : public adbc::driver::Statement<DriverNostromoStatement> {
public:
  constexpr static std::string_view kErrorPrefix = "[NostromoDB]";

  Status InitImpl(void* parent) {
    auto& connection = *reinterpret_cast<DriverNostromoConnection*>(parent);
    _mgr = connection.mgr();
    return Base::InitImpl(parent);
  }  

  Result<int64_t> ExecuteQueryImpl(QueryState& state, ArrowArrayStream* stream) {
    return -1;
  }

  Result<int64_t> ExecuteQueryImpl(PreparedState& state, ArrowArrayStream* stream) {
    QueryState query_state{state.query};
    return ExecuteQueryImpl(query_state, stream);
  }
  
  auto mgr() {
    return _mgr;
  }

  nostromodb::DbManager* _mgr{nullptr};
};
}

extern "C" AdbcStatusCode AdbcDriverNostromoInit(int version, void* raw_driver,
                                                AdbcError* error) {
  using ExampleDriver =
      adbc::driver::Driver<DriverNostromoDatabase, DriverNostromoConnection,
                           DriverNostromoStatement>;
  return ExampleDriver::Init(version, raw_driver, error);
}

int main()
{
return 1;
}
