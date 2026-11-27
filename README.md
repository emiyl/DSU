# DSU Touch

DSU Touch publishes controller input and up to two simultaneous touchscreen
contacts over the Cemuhook DSU protocol. It supports desktop SDL and Nintendo
Switch/Switch 2 builds.

## Build

Desktop:

```sh
cmake --preset desktop
cmake --build --preset desktop --parallel 4
./build/desktop/dsu-controller
```

Nintendo Switch:

```sh
cmake --preset switch1
cmake --build --preset switch1 --parallel 4
```

Nintendo Switch 2:

```sh
cmake --preset switch2
cmake --build --preset switch2 --parallel 4
```

## Protocol

The server listens on UDP port `26760` and sends two DSU touch records in each
controller-data packet. Touch coordinates use DSU's unsigned 16-bit range:
X increases rightward and Y increases downward.

- [DSU_PROTOCOL.md](./DSU_PROTOCOL.md)

