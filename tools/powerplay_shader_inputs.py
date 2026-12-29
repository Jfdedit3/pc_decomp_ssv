"""Read matrix-skinning vertex shaders directly from the PC PowerPlay archives."""
from pathlib import Path
import struct

from ark import Archive
from build_vk_boot_shaders import without_debug
from program_pack.generate import unpack_lzss
from sm3_census import iter_cxf_blobs


def powerplay_shaders(data):
    """Yield (archive name, row, combo name, normalized SM3) without extracting files."""
    paths = sorted(p for p in Path(data).iterdir() if p.name.lower().endswith('powerplays.ark'))
    for path in paths:
        archive = Archive(path)
        try:
            # The shader container is usually first by offset. Some archives
            # store it elsewhere or omit it. Read only the header of each row.
            for record in archive.iter_records(False):
                if record.stored_size < 16:
                    continue
                archive.fp.seek(record.offset)
                head = archive.fp.read(9)
                compressed = head[4] & 15 == 15 and head[5:] == b'CXF\0'
                if not compressed and head[:4] != b'CXF\0':
                    continue
                size = struct.unpack_from('<I', head)[0] if compressed else record.stored_size
                if not 16 <= size <= 8 << 20 or record.stored_size > 8 << 20:
                    raise ValueError(f'Unexpected CXF size in {path.name} row {record.index}')
                raw = archive.read_payload(record)
                cxf = unpack_lzss(raw, 4, size) if compressed else raw
                if len(cxf) != size or cxf[:4] != b'CXF\0':
                    raise ValueError(f'Invalid CXF in {path.name} row {record.index}')
                count = struct.unpack_from('<I', cxf, 12)[0]
                stages = 0
                for combo, code in iter_cxf_blobs(cxf):
                    stages += 1
                    if code[:4] == b'\x00\x03\xfe\xff' and b'vertexTextureSkinning_matrixTexture\0' in code:
                        yield path.name, record.index, combo, without_debug(code)
                if stages != count * 2:
                    raise ValueError(f'Incomplete CXF in {path.name} row {record.index}')
        finally:
            archive.fp.close()
