# NostromoDB ADBC driver
## Build
```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cd build
ninja
```
Python virtual environment
```
python3 -m venv .venv
source .venv/bin/activate
pip3 install adbc_driver_manager
pip3 install pyarrow
```
Run a sample python application
```
LD_PRELOAD=/lib/x86_64-linux-gnu/libjemalloc.so python3 driver/driver.py
```
`LD_PRELOAD` is needed to avoid a loading error of `libjemalloc.so`