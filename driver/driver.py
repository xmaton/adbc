from pathlib import Path

from adbc_driver_manager import dbapi

def connect():
    build_dir = Path(__file__).parent.parent / "build" / "driver"
    print(build_dir)

    for lib in [
        "libdriver_nostromo.dylib",
        "libdriver_nostromo.so",
        "driver_nostromo.dll",
    ]:
        driver_lib = build_dir / lib
        if driver_lib.exists():
            return dbapi.connect(
                driver=str(driver_lib.resolve()), db_kwargs={}
            )

    # Try to find it on the dynamic loader path
    return dbapi.connect(driver="driver_nostromo", db_kwargs={})

def main():
    import pyarrow

    print("Nostromo driver")
    with connect() as con:
        with con.cursor() as cur:
            cur.execute("SELECT 1+2, 'aaa'")
            print(cur.fetchall())
            cur.execute("insert into t values ({'a': 1, 'b': '1'}, {'a': 2, 'b': '2'}, {'a': 3, 'b': '3'}); select a,b from t")
            print(cur.fetchall())

if __name__ == "__main__":
    main()