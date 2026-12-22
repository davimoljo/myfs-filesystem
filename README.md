<div align="center">

# 💾 myFS

**A Unix-style, i-node based file system written from scratch in C, running on a virtual disk.**

<a href="README.md"><img src="https://img.shields.io/badge/Read%20in-English-1F6FEB?style=for-the-badge" alt="Read in English"></a>
<a href="README.pt-BR.md"><img src="https://img.shields.io/badge/Ler%20em-Portugu%C3%AAs-2DA44E?style=for-the-badge" alt="Ler em Português"></a>

<br/><br/>

<img src="https://img.shields.io/badge/C-00599C?style=for-the-badge&logo=c&logoColor=white" alt="C">
<img src="https://img.shields.io/badge/Linux%20%2F%20WSL-FCC624?style=for-the-badge&logo=linux&logoColor=black" alt="Linux / WSL">

</div>

---

## 📖 About

**myFS** is a file system built from the ground up to understand what really happens below `open()`, `read()` and `write()`.

It runs on a **virtual disk**: a regular file on your machine split into 512-byte sectors. myFS registers itself with a small **Virtual File System (VFS)** layer, the same way a real kernel lets several file systems coexist. An interactive terminal simulator then lets you build disks, format them, mount them, and create, write and read files, all byte by byte on the disk.

Everything a real file system needs is here: a **superblock**, an **i-node table**, a **free-block bitmap**, **directory entries** and an **open file table**.

## ✨ Highlights

- 🧱 **Real on-disk layout**: superblock, i-node area, block bitmap and data region, all computed when the disk is formatted.
- 🔏 **Magic signature** (`0x4D594653`, `"MYFS"`) so a disk is only mounted if it really holds a myFS file system.
- 📐 **Configurable block size**: any multiple of the 512-byte sector.
- 🗺️ **Bitmap block allocation**: 1 bit per block, so free space is tracked compactly.
- 🗂️ **256 i-nodes**, with the root directory at i-node 1.
- 📂 **Open file table** of up to 128 descriptors, each with its own read/write cursor.
- 💽 **Write-through design**: i-nodes and the bitmap go to disk as soon as they change, so unmounting never loses data.
- 🔌 **Pluggable**: implements the VFS interface, so the simulator calls it like any other file system driver.

## 🏗️ Architecture

```mermaid
flowchart TD
    U["👤 User (interactive terminal)"] --> S["Simulator<br/><code>main.c</code>"]
    S --> V["Virtual File System<br/><code>vfs.c</code>"]
    V --> M["⭐ myFS<br/><code>myfs.c</code>"]
    M --> I["I-node layer<br/><code>inode.c</code>"]
    M --> D["Virtual disk<br/><code>disk.c</code>"]
    I --> D
    D --> F[("disk image<br/><code>*.dsk</code>")]
```

| File | Role |
|------|------|
| ⭐ `myfs.c` / `myfs.h` | **The file system itself**: format, mount, open, read, write and close, plus block/i-node allocation and the open file table |
| `vfs.c` / `vfs.h` | Virtual File System: routes calls to the registered file system and manages descriptors |
| `inode.c` / `inode.h` | Reads, writes and updates i-nodes on disk |
| `disk.c` / `disk.h` | Virtual disk: reads and writes 512-byte sectors in a host file |
| `util.c` / `util.h` | Helpers to pack and unpack integers in byte buffers |
| `main.c` | Interactive menu-driven simulator |

## 🗄️ On-disk layout

```
┌──────────┬──────────┬─────────────────┬──────────────────┬─────────────────────────┐
│ sector 0 │ sector 1 │  sectors 2–33   │  sectors 34 ...  │          ...            │
│Superblock│ (unused) │ I-nodes (256,   │   Block bitmap   │       Data blocks       │
│          │          │  8 per sector)  │ (1 bit / block)  │                         │
└──────────┴──────────┴─────────────────┴──────────────────┴─────────────────────────┘
```

**Superblock** (sector 0), each field 4 bytes:

| Field | Meaning |
|-------|---------|
| `magic` | `0x4D594653` ("MYFS") |
| `blockSize` | block size in bytes |
| `sectorsPerBlock` | `blockSize / 512` |
| `numInodes` | 256 |
| `bitmapStart` / `bitmapSectors` | where the bitmap is and how many sectors it takes |
| `dataStart` | first sector of data block 0 |
| `numBlocks` | total number of data blocks |

**Directory entry**: 256 bytes, 2 per sector.

```
┌───────────────┬──────────────────────────────────────┐
│ inumber (4 B) │ name (252 B, up to 251 chars + '\0') │
└───────────────┴──────────────────────────────────────┘
   inumber = 0 → empty slot
```

## 🚀 Getting started

### Prerequisites

- `gcc`
- Linux, macOS, or Windows with **WSL**

### Build

```bash
git clone https://github.com/davimoljo/myfs-filesystem.git
cd myfs-filesystem
gcc -Wall -o myfs *.c
```

### Run

```bash
./myfs              # start the simulator
./myfs disk.dsk     # start it with an existing disk already connected
```

## 🕹️ Usage walkthrough

The simulator is menu-driven. Each option is picked by its highlighted letter:

```
MAIN Menu:                                             Disks: 0 / Root Disk: -1
     [D]isk operations
     [F]ile system management
    f[I]le operations
   di[R]ectory operations
     [Q]uit
```

A full session, from an empty folder to a file that is written and then read back:

| # | Menu | Action | Input |
|---|------|--------|-------|
| 1 | **D**isk | **B**uild a disk | file `demo.dsk`, `64` cylinders |
| 2 | **D**isk | **C**onnect it | `demo.dsk` → becomes disk `0` |
| 3 | **F**ile system | **F**ormat | disk `0`, filesystem ID `1` (myFS), block size `8` sectors (4 KB) |
| 4 | **F**ile system | **M**ount as root | disk `0`, filesystem ID `1` |
| 5 | f**I**le | **O**pen (creates it) | `/hello.txt` → FD `1` |
| 6 | f**I**le | **W**rite | FD `1`, `30` bytes |
| 7 | f**I**le | **C**lose, then **O**pen again | FD `1`, then `/hello.txt` |
| 8 | f**I**le | **R**ead | FD `1`, `30` bytes |
| 9 | **F**ile system | **U**nmount | |

Expected output:

```
-- Building... Disk demo.dsk successfully (re)built
-- Connecting... Disk demo.dsk successfully connected
-- Formatting... Disk 0 successfully formatted.
-- Mounting... Disk 0 successfully mounted as root filesystem.
-- Opening... File /hello.txt successfully opened as FD 1.
-- Writing... File /hello.txt successfully wrote. 30 bytes wrote.
-- Reading... File /hello.txt successfully read. 30 bytes read.
/hello.txt/hello.txt/hello.txt
-- Unmounting... Disk 0 successfully unmounted as root filesystem.
```

> 💡 The simulator fills written data with the file path repeated, which is why `/hello.txt` comes back three times.

## 🗺️ Roadmap

- [x] Disk formatting (superblock, i-node table, bitmap, root directory)
- [x] Mount / unmount with signature check
- [x] Block allocation and release through the bitmap
- [x] Open (creating files that don't exist yet), read, write and close
- [x] Registration with the VFS
- [ ] Directory operations: open, list, link, unlink and close
- [ ] Nested directories (paths are currently resolved in the root directory)

## 📁 Project structure

```
myfs-filesystem/
├── myfs.c / myfs.h     ⭐ file system implementation
├── vfs.c / vfs.h       virtual file system layer
├── inode.c / inode.h   i-node persistence
├── disk.c / disk.h     virtual disk (512-byte sectors)
├── util.c / util.h     byte packing helpers
└── main.c              interactive simulator
```

## 👤 Author

**Davi Moljo Domingues**: [@davimoljo](https://github.com/davimoljo)

<div align="center">

⭐ If you found this project interesting, consider giving it a star!

</div>
