import argparse
from io import BytesIO
from os import SEEK_END
from pathlib import Path
from struct import Struct
from tempfile import TemporaryDirectory

IFAT_MAGIC = b"iFAT"
IFAT_VERSION = 1
IFAT_BLOCK_SIZE = 4096
IFAT_BLOCK_INODE_TABLE = 1
IFAT_BLOCK_FAT = 2
IFAT_ROOT_INO = 1
IFAT_FAT_RESERVED = 0xFFFFFFFE
IFAT_FAT_EOC = 0xFFFFFFFF

S_IFREG = 0o10000
S_IFDIR = 0o20000
MAX_FILE_NAME_LEN = 255

IFAT_SUPER = Struct("<4sIII")
IFAT_DISK_INODE = Struct("<QIHH")
IFAT_DISK_ENTRY = Struct(f"<I{MAX_FILE_NAME_LEN + 1}s")
IFAT_FAT_ENTRY = Struct("<I")
IFAT_INODE_COUNT = IFAT_BLOCK_SIZE // IFAT_DISK_INODE.size


def make_ifat_root(files):
    if len(files) > IFAT_INODE_COUNT - 2:
        raise ValueError("too many files")

    root = BytesIO()
    root.write(IFAT_DISK_ENTRY.pack(IFAT_ROOT_INO, b"."))
    root.write(IFAT_DISK_ENTRY.pack(IFAT_ROOT_INO, b".."))

    names = {b".", b".."}
    for ino, path in enumerate(files, 2):
        name = path.name.removesuffix(".out").encode("utf-8")
        if not name or len(name) > MAX_FILE_NAME_LEN or b":" in name:
            raise ValueError(f"invalid file name: {path}")
        if name in names:
            raise ValueError(f"duplicate file name: {name!r}")
        names.add(name)
        root.write(IFAT_DISK_ENTRY.pack(ino, name))
    return root

def make_ifat(image, num_blocks, files):
    entries = IFAT_BLOCK_SIZE // IFAT_FAT_ENTRY.size
    num_fat_blocks = (num_blocks + entries - 1) // entries
    first_data_block = IFAT_BLOCK_FAT + num_fat_blocks
    if num_blocks <= first_data_block or num_blocks > IFAT_FAT_RESERVED:
        raise ValueError("invalid number of blocks")

    # image 是新建的空文件，扩展后未写入的区域均为零。
    image.truncate(num_blocks * IFAT_BLOCK_SIZE)
    image.write(IFAT_SUPER.pack(IFAT_MAGIC, IFAT_VERSION,
                                IFAT_BLOCK_SIZE, num_blocks))

    fat_offset = IFAT_BLOCK_FAT * IFAT_BLOCK_SIZE
    reserved = IFAT_FAT_ENTRY.pack(IFAT_FAT_RESERVED)
    image.seek(fat_offset)
    image.write(reserved * first_data_block)
    image.seek(fat_offset + num_blocks * IFAT_FAT_ENTRY.size)
    image.write(reserved * (num_fat_blocks * entries - num_blocks))

    next_block = first_data_block

    def write_inode(ino, file_type, nlinks, src):
        nonlocal next_block

        size = src.seek(0, SEEK_END)
        src.seek(0)
        count = (size + IFAT_BLOCK_SIZE - 1) // IFAT_BLOCK_SIZE
        end = next_block + count
        if end > num_blocks:
            raise ValueError(f"no space for inode {ino}")

        first = next_block if size else 0
        image.seek(IFAT_BLOCK_INODE_TABLE * IFAT_BLOCK_SIZE +
                   ino * IFAT_DISK_INODE.size)
        image.write(IFAT_DISK_INODE.pack(size, first, file_type, nlinks))
        if not size:
            return

        image.seek(fat_offset + first * IFAT_FAT_ENTRY.size)
        for block in range(first + 1, end):
            image.write(IFAT_FAT_ENTRY.pack(block))
        image.write(IFAT_FAT_ENTRY.pack(IFAT_FAT_EOC))

        image.seek(first * IFAT_BLOCK_SIZE)
        while size:
            data = src.read(min(size, IFAT_BLOCK_SIZE))
            if not data:
                raise ValueError(f"short read for inode {ino}")
            image.write(data)
            size -= len(data)
        next_block = end

    write_inode(IFAT_ROOT_INO, S_IFDIR, 2, make_ifat_root(files))
    for ino, path in enumerate(files, 2):
        if not path.is_file():
            raise ValueError(f"not a regular file: {path}")
        with path.open("rb") as src:
            write_inode(ino, S_IFREG, 1, src)
    return num_blocks - next_block

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--blocks", type=int, default=4096)
    parser.add_argument("image", type=Path)
    parser.add_argument("files", nargs="*", type=Path)
    args = parser.parse_args()

    try:
        if any(path.resolve() == args.image.resolve() for path in args.files):
            raise ValueError("image is also an input file")

        with TemporaryDirectory(dir=args.image.parent) as tmp:
            path = Path(tmp) / "ifat.img"
            with path.open("wb") as image:
                free = make_ifat(image, args.blocks, args.files)
            path.replace(args.image)
    except (OSError, ValueError) as err:
        parser.error(str(err))

    print(f"{args.image}: {args.blocks} blocks, {free} free, "
          f"{len(args.files)} files")


if __name__ == "__main__":
    main()
