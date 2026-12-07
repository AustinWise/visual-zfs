use std::ffi::{CStr, c_char};
use std::fmt::Write;

use zpool_sys::{
    VZ_SA_BSWAP_ACL, VZ_SA_BSWAP_UINT8_ARRAY, VZ_SA_BSWAP_UINT16_ARRAY, VZ_SA_BSWAP_UINT32_ARRAY,
    VZ_SA_BSWAP_UINT64_ARRAY, vz_blkptr_t, vz_sa_attr_raw_t, vz_uberblock_t,
};

use crate::models::{BlkptrInfo, DvaInfo, HistogramBucket, UberblockInfo};

const S_IFMT: u64 = 0o170000;
const S_IFSOCK: u64 = 0o140000;
const S_IFLNK: u64 = 0o120000;
const S_IFREG: u64 = 0o100000;
const S_IFBLK: u64 = 0o060000;
const S_IFDIR: u64 = 0o040000;
const S_IFCHR: u64 = 0o020000;
const S_IFIFO: u64 = 0o010000;
const S_ISUID: u64 = 0o004000;
const S_ISGID: u64 = 0o002000;
const S_ISVTX: u64 = 0o001000;

const DNODE_FLAG_USED_BYTES: u8 = 1 << 0;
const DNODE_FLAG_USERUSED_ACCOUNTED: u8 = 1 << 1;
const DNODE_FLAG_SPILL_BLKPTR: u8 = 1 << 2;
const DNODE_FLAG_USEROBJUSED_ACCOUNTED: u8 = 1 << 3;

const DMU_META_DNODE_OBJECT: u64 = 0;
const DMU_USERUSED_OBJECT: u64 = u64::MAX;
const DMU_GROUPUSED_OBJECT: u64 = u64::MAX - 1;
const DMU_PROJECTUSED_OBJECT: u64 = u64::MAX - 2;

pub(crate) fn c_buf_to_string(buf: &[c_char]) -> String {
    if buf.is_empty() {
        return String::new();
    }
    // Ensure we never read past `buf` even if not NUL-terminated.
    let bytes: &[u8] = unsafe { std::slice::from_raw_parts(buf.as_ptr().cast::<u8>(), buf.len()) };
    let nul_pos = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
    String::from_utf8_lossy(&bytes[..nul_pos]).into_owned()
}

pub(crate) unsafe fn c_ptr_to_string(ptr: *const c_char) -> String {
    if ptr.is_null() {
        String::new()
    } else {
        unsafe { CStr::from_ptr(ptr) }
            .to_string_lossy()
            .into_owned()
    }
}

pub(crate) unsafe fn c_ptr_to_opt_string(ptr: *const c_char) -> Option<String> {
    if ptr.is_null() {
        None
    } else {
        Some(unsafe { c_ptr_to_string(ptr) })
    }
}

pub(crate) fn hex_encode(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        out.push(HEX[(b >> 4) as usize] as char);
        out.push(HEX[(b & 0x0f) as usize] as char);
    }
    out
}

pub(crate) fn format_cksum(words: &[u64; 4]) -> String {
    format!(
        "{:016x}:{:016x}:{:016x}:{:016x}",
        words[0], words[1], words[2], words[3]
    )
}

pub(crate) fn convert_blkptr(bp: &vz_blkptr_t) -> BlkptrInfo {
    let ndvas = (bp.ndvas as usize).min(3);
    let mut dvas = Vec::with_capacity(ndvas);
    for dva in &bp.dvas[..ndvas] {
        dvas.push(DvaInfo {
            vdev: dva.vdev.to_string(),
            offset: dva.offset.to_string(),
            offset_hex: format!("0x{:x}", dva.offset),
            asize: dva.asize.to_string(),
            asize_hex: format!("0x{:x}", dva.asize),
            grid: dva.grid.to_string(),
            gang: dva.gang != 0,
        });
    }

    BlkptrInfo {
        is_hole: bp.is_hole != 0,
        is_embedded: bp.is_embedded != 0,
        is_gang: bp.is_gang != 0,
        is_encrypted: bp.is_encrypted != 0,
        is_dedup: bp.is_dedup != 0,
        byteorder: if bp.byteorder != 0 {
            "LE".to_string()
        } else {
            "BE".to_string()
        },
        level: bp.level,
        type_id: bp.type_id,
        type_name: c_buf_to_string(&bp.type_name),
        compress_id: bp.compress_id,
        compress_name: c_buf_to_string(&bp.compress_name),
        checksum_id: bp.checksum_id,
        checksum_name: c_buf_to_string(&bp.checksum_name),
        lsize: bp.lsize.to_string(),
        psize: bp.psize.to_string(),
        asize: bp.asize.to_string(),
        logical_birth: bp.logical_birth.to_string(),
        physical_birth: bp.physical_birth.to_string(),
        fill: bp.fill.to_string(),
        checksum: format_cksum(&bp.cksum),
        dvas,
        formatted: c_buf_to_string(&bp.formatted),
    }
}

pub(crate) fn convert_uberblock(ub: &vz_uberblock_t) -> UberblockInfo {
    UberblockInfo {
        slot: ub.slot,
        valid: ub.valid != 0,
        checksum_valid: ub.checksum_valid != 0,
        magic: format!("0x{:016x}", ub.magic),
        version: ub.version.to_string(),
        txg: ub.txg.to_string(),
        guid_sum: ub.guid_sum.to_string(),
        timestamp: ub.timestamp.to_string(),
        software_version: ub.software_version.to_string(),
        mmp_magic: format!("0x{:016x}", ub.mmp_magic),
        mmp_delay: ub.mmp_delay.to_string(),
        mmp_config: ub.mmp_config.to_string(),
        checkpoint_txg: ub.checkpoint_txg.to_string(),
        raidz_reflow_state: ub.raidz_reflow_state.to_string(),
        raidz_reflow_offset: ub.raidz_reflow_offset.to_string(),
        rootbp: convert_blkptr(&ub.rootbp),
    }
}

pub(crate) fn format_display_obj_id(obj_id: u64) -> (String, bool) {
    match obj_id {
        DMU_META_DNODE_OBJECT => ("0".to_string(), true),
        DMU_USERUSED_OBJECT => ("-1".to_string(), true),
        DMU_GROUPUSED_OBJECT => ("-2".to_string(), true),
        DMU_PROJECTUSED_OBJECT => ("-3".to_string(), true),
        other => (other.to_string(), false),
    }
}

pub(crate) fn dnode_flag_names(dn_flags: u8) -> Vec<String> {
    let mut names = Vec::new();
    if (dn_flags & DNODE_FLAG_USED_BYTES) != 0 {
        names.push("USED_BYTES".to_string());
    }
    if (dn_flags & DNODE_FLAG_USERUSED_ACCOUNTED) != 0 {
        names.push("USERUSED_ACCOUNTED".to_string());
    }
    if (dn_flags & DNODE_FLAG_USEROBJUSED_ACCOUNTED) != 0 {
        names.push("USEROBJUSED_ACCOUNTED".to_string());
    }
    if (dn_flags & DNODE_FLAG_SPILL_BLKPTR) != 0 {
        names.push("SPILL_BLKPTR".to_string());
    }
    names
}

pub(crate) fn dirent_type_name(dtype: u8) -> &'static str {
    match dtype {
        0 => "Not Specified",
        1 => "FIFO",
        2 => "Character Device",
        4 => "Directory",
        6 => "Block Device",
        8 => "Regular File",
        10 => "Symbolic Link",
        12 => "Socket",
        13 => "Door",
        14 => "Event Port",
        _ => "Unknown",
    }
}

pub(crate) fn mode_file_type(mode: u64) -> &'static str {
    match mode & S_IFMT {
        S_IFREG => "Regular File",
        S_IFDIR => "Directory",
        S_IFLNK => "Symbolic Link",
        S_IFIFO => "FIFO",
        S_IFCHR => "Character Device",
        S_IFBLK => "Block Device",
        S_IFSOCK => "Socket",
        _ => "Unknown",
    }
}

pub(crate) fn format_posix_mode(mode: u64) -> String {
    let mut out = String::with_capacity(10);
    out.push(match mode & S_IFMT {
        S_IFDIR => 'd',
        S_IFLNK => 'l',
        S_IFCHR => 'c',
        S_IFBLK => 'b',
        S_IFIFO => 'p',
        S_IFSOCK => 's',
        S_IFREG => '-',
        _ => '?',
    });

    out.push(if (mode & 0o400) != 0 { 'r' } else { '-' });
    out.push(if (mode & 0o200) != 0 { 'w' } else { '-' });
    out.push(if (mode & S_ISUID) != 0 {
        if (mode & 0o100) != 0 { 's' } else { 'S' }
    } else if (mode & 0o100) != 0 {
        'x'
    } else {
        '-'
    });

    out.push(if (mode & 0o040) != 0 { 'r' } else { '-' });
    out.push(if (mode & 0o020) != 0 { 'w' } else { '-' });
    out.push(if (mode & S_ISGID) != 0 {
        if (mode & 0o010) != 0 { 's' } else { 'S' }
    } else if (mode & 0o010) != 0 {
        'x'
    } else {
        '-'
    });

    out.push(if (mode & 0o004) != 0 { 'r' } else { '-' });
    out.push(if (mode & 0o002) != 0 { 'w' } else { '-' });
    out.push(if (mode & S_ISVTX) != 0 {
        if (mode & 0o001) != 0 { 't' } else { 'T' }
    } else if (mode & 0o001) != 0 {
        'x'
    } else {
        '-'
    });

    out
}

pub(crate) fn zpl_pflag_names(pflags: u64) -> Vec<String> {
    const FLAGS: &[(u64, &str)] = &[
        (0x0000_0000_0000_0001, "ZFS_XATTR"),
        (0x0000_0000_0000_0002, "ZFS_INHERIT_ACE"),
        (0x0000_0000_0000_0004, "ZFS_ACL_TRIVIAL"),
        (0x0000_0000_0000_0008, "ZFS_ACL_OBJ_ACE"),
        (0x0000_0000_0000_0010, "ZFS_ACL_PROTECTED"),
        (0x0000_0000_0000_0020, "ZFS_ACL_DEFAULTED"),
        (0x0000_0000_0000_0040, "ZFS_ACL_AUTO_INHERIT"),
        (0x0000_0000_0000_0080, "ZFS_BONUS_SCANSTAMP"),
        (0x0000_0000_0000_0100, "ZFS_NO_EXECS_DENIED"),
        (0x0000_0001_0000_0000, "ZFS_READONLY"),
        (0x0000_0002_0000_0000, "ZFS_HIDDEN"),
        (0x0000_0004_0000_0000, "ZFS_SYSTEM"),
        (0x0000_0008_0000_0000, "ZFS_ARCHIVE"),
        (0x0000_0010_0000_0000, "ZFS_IMMUTABLE"),
        (0x0000_0020_0000_0000, "ZFS_NOUNLINK"),
        (0x0000_0040_0000_0000, "ZFS_APPENDONLY"),
        (0x0000_0080_0000_0000, "ZFS_NODUMP"),
        (0x0000_0100_0000_0000, "ZFS_OPAQUE"),
        (0x0000_0200_0000_0000, "ZFS_AV_QUARANTINED"),
        (0x0000_0400_0000_0000, "ZFS_AV_MODIFIED"),
        (0x0000_0800_0000_0000, "ZFS_REPARSE"),
        (0x0000_1000_0000_0000, "ZFS_OFFLINE"),
        (0x0000_2000_0000_0000, "ZFS_SPARSE"),
        (0x0000_4000_0000_0000, "ZFS_PROJINHERIT"),
        (0x0000_8000_0000_0000, "ZFS_PROJID"),
    ];
    let mut out = Vec::new();
    for &(bit, name) in FLAGS {
        if (pflags & bit) != 0 {
            out.push(name.to_string());
        }
    }
    out
}

pub(crate) fn is_printable_cstr(buf: &[u8]) -> bool {
    if buf.is_empty() {
        return true;
    }
    let mut end = buf.len();
    while end > 0 && buf[end - 1] == 0 {
        end -= 1;
    }
    for &c in &buf[..end] {
        if c == 0 {
            return false;
        }
        if c < 0x20 && c != b'\t' && c != b'\n' && c != b'\r' {
            return false;
        }
        if c == 0x7f {
            return false;
        }
    }
    true
}

pub(crate) fn trim_nul_cstr(buf: &[u8]) -> String {
    let mut end = buf.len();
    while end > 0 && buf[end - 1] == 0 {
        end -= 1;
    }
    String::from_utf8_lossy(&buf[..end]).into_owned()
}

pub(crate) fn sa_bswap_name(bswap_type: u8) -> &'static str {
    match u32::from(bswap_type) {
        VZ_SA_BSWAP_UINT64_ARRAY => "UINT64_ARRAY",
        VZ_SA_BSWAP_UINT32_ARRAY => "UINT32_ARRAY",
        VZ_SA_BSWAP_UINT16_ARRAY => "UINT16_ARRAY",
        VZ_SA_BSWAP_UINT8_ARRAY => "UINT8_ARRAY",
        VZ_SA_BSWAP_ACL => "ACL",
        _ => "UNKNOWN",
    }
}

pub(crate) fn format_sa_attr_summary(attr: &vz_sa_attr_raw_t, attr_name: &str) -> String {
    let len = attr.safe_len as usize;
    let data = &attr.raw_bytes[..(attr.raw_bytes_len as usize)];
    if len == 0 || data.is_empty() {
        return "(empty)".to_string();
    }

    if attr_name == "ZPL_MODE" && len == 8 && data.len() >= 8 {
        let mode = u64::from_ne_bytes(data[..8].try_into().unwrap());
        return format!("{} (0{:o})", format_posix_mode(mode), mode);
    }

    if attr_name == "ZPL_FLAGS" && len == 8 && data.len() >= 8 {
        let pflags = u64::from_ne_bytes(data[..8].try_into().unwrap());
        return format!("0x{pflags:x}");
    }

    if attr_name == "ZPL_RDEV" && len == 8 && data.len() >= 8 {
        let rdev = u64::from_ne_bytes(data[..8].try_into().unwrap());
        return format!("0x{rdev:016x}");
    }

    if matches!(
        attr_name,
        "ZPL_ATIME" | "ZPL_MTIME" | "ZPL_CTIME" | "ZPL_CRTIME"
    ) && len == 16
        && data.len() >= 16
    {
        let sec = u64::from_ne_bytes(data[0..8].try_into().unwrap());
        let nsec = u64::from_ne_bytes(data[8..16].try_into().unwrap());
        return format!("{sec}.{nsec:09} s");
    }

    if attr_name == "ZPL_SYMLINK" && attr.data_is_printable != 0 {
        let take = data.len().min(255);
        return trim_nul_cstr(&data[..take]);
    }

    if attr_name == "ZPL_DXATTR" {
        return format!("packed nvlist ({len} B)");
    }

    let bswap = u32::from(attr.bswap_type);

    if bswap == VZ_SA_BSWAP_UINT64_ARRAY && len.is_multiple_of(8) {
        let count = len / 8;
        if count == 1 && data.len() >= 8 {
            let v = u64::from_ne_bytes(data[..8].try_into().unwrap());
            return v.to_string();
        }
        let show = count.min(6).min(data.len() / 8);
        let mut s = String::from("[");
        for i in 0..show {
            if i > 0 {
                s.push_str(", ");
            }
            let v = u64::from_ne_bytes(data[i * 8..(i + 1) * 8].try_into().unwrap());
            let _ = write!(s, "{v}");
        }
        if count > show {
            s.push_str(", ...");
        }
        s.push(']');
        return s;
    }

    if bswap == VZ_SA_BSWAP_UINT32_ARRAY && len.is_multiple_of(4) {
        let count = len / 4;
        if count == 1 && data.len() >= 4 {
            let v = u32::from_ne_bytes(data[..4].try_into().unwrap());
            return v.to_string();
        }
        let show = count.min(8).min(data.len() / 4);
        let mut s = String::from("[");
        for i in 0..show {
            if i > 0 {
                s.push_str(", ");
            }
            let v = u32::from_ne_bytes(data[i * 4..(i + 1) * 4].try_into().unwrap());
            let _ = write!(s, "{v}");
        }
        if count > show {
            s.push_str(", ...");
        }
        s.push(']');
        return s;
    }

    if bswap == VZ_SA_BSWAP_UINT16_ARRAY && len.is_multiple_of(2) {
        let count = len / 2;
        if count == 1 && data.len() >= 2 {
            let v = u16::from_ne_bytes(data[..2].try_into().unwrap());
            return v.to_string();
        }
        let show = count.min(8).min(data.len() / 2);
        let mut s = String::from("[");
        for i in 0..show {
            if i > 0 {
                s.push_str(", ");
            }
            let v = u16::from_ne_bytes(data[i * 2..(i + 1) * 2].try_into().unwrap());
            let _ = write!(s, "{v}");
        }
        if count > show {
            s.push_str(", ...");
        }
        s.push(']');
        return s;
    }

    if bswap == VZ_SA_BSWAP_ACL {
        return format!("{len} B (ZFS ACEs)");
    }

    if len <= 128 && attr.data_is_printable != 0 {
        let trimmed = trim_nul_cstr(data);
        if !trimmed.is_empty() {
            return trimmed;
        }
    }

    format!("{len} bytes")
}

pub(crate) fn build_histogram(histo: &[u64], shift_offset: u8) -> Vec<HistogramBucket> {
    let first_non_zero = histo.iter().position(|&c| c > 0);
    let last_non_zero = histo.iter().rposition(|&c| c > 0);

    let (Some(min_idx), Some(max_idx)) = (first_non_zero, last_non_zero) else {
        return Vec::new();
    };

    let mut buckets = Vec::with_capacity(max_idx - min_idx + 1);
    for (idx, &count) in histo.iter().enumerate().take(max_idx + 1).skip(min_idx) {
        let shift_u32 = idx as u32 + u32::from(shift_offset);
        let shift = u8::try_from(shift_u32).unwrap_or(u8::MAX);
        let min_bytes = if shift_u32 < 64 { 1u64 << shift_u32 } else { 0 };
        let max_bytes = if shift_u32 < 63 {
            1u64 << (shift_u32 + 1)
        } else {
            u64::MAX
        };
        buckets.push(HistogramBucket {
            shift,
            min_bytes: min_bytes.to_string(),
            max_bytes: max_bytes.to_string(),
            count: count.to_string(),
        });
    }
    buckets
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn posix_mode_and_file_type_formatting() {
        assert_eq!(format_posix_mode(0o040755), "drwxr-xr-x");
        assert_eq!(mode_file_type(0o040755), "Directory");
        assert_eq!(format_posix_mode(0o100644), "-rw-r--r--");
        assert_eq!(mode_file_type(0o100644), "Regular File");
        assert_eq!(format_posix_mode(0o120777), "lrwxrwxrwx");
        assert_eq!(mode_file_type(0o120777), "Symbolic Link");
        assert_eq!(format_posix_mode(0o104755), "-rwsr-xr-x");
        assert_eq!(format_posix_mode(0o041777), "drwxrwxrwt");
    }

    #[test]
    fn hex_and_display_obj_id_helpers() {
        assert_eq!(hex_encode(&[0xde, 0xad, 0xbe, 0xef]), "deadbeef");
        assert_eq!(format_display_obj_id(0), ("0".to_string(), true));
        assert_eq!(format_display_obj_id(u64::MAX), ("-1".to_string(), true));
        assert_eq!(
            format_display_obj_id(u64::MAX - 1),
            ("-2".to_string(), true)
        );
        assert_eq!(
            format_display_obj_id(u64::MAX - 2),
            ("-3".to_string(), true)
        );
        assert_eq!(format_display_obj_id(34), ("34".to_string(), false));

        let flags = zpl_pflag_names(0x8408_0000_0144);
        assert!(flags.contains(&"ZFS_ACL_TRIVIAL".to_string()));
        assert!(flags.contains(&"ZFS_ACL_AUTO_INHERIT".to_string()));
        assert!(flags.contains(&"ZFS_NO_EXECS_DENIED".to_string()));
        assert!(flags.contains(&"ZFS_ARCHIVE".to_string()));
        assert!(flags.contains(&"ZFS_AV_MODIFIED".to_string()));
        assert!(flags.contains(&"ZFS_PROJID".to_string()));
    }
}
