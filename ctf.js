"use strict";

var ref = require('ref');
var ffi = require('ffi');
var assert = require('assert');
var Struct = require('ref-struct');
var fs = require('fs');

//general C typedefs
//TODO: make sure size_t is always the right size
var size_t = ref.types.ulong;
var ssize_t = ref.types.long;
var off_t = ref.types.long;
var char_p = ref.refType('char');
var void_p = ref.refType('void');
var int_p = ref.refType('int');
var function_p = void_p; //TODO: find a better way to represent function pointers in ffi.Library

//libctf
var ctf_file_t_p = void_p;
var ctf_id_t = ref.types.long;
var libctf = ffi.Library('libctf', {
  'ctf_open': [ctf_file_t_p, ['string', int_p]],
  'ctf_close': ['void', [ctf_file_t_p]],
  'ctf_type_lname': [ssize_t, [ctf_file_t_p, ctf_id_t, char_p, ref.types.size_t]],
  'ctf_type_iter': ['int', [ctf_file_t_p, function_p, void_p]]
});

//libelf and gelf
var unsigned = ref.types.uint32; //TODO: make sure this is true
var EV_NONE = 0;
var EV_CURRENT = 1; //This is the version we are copy-pasting from headers.
var Elf_p = ref.refType('void');
var Elf_Scn_p = ref.refType('void');
var Elf_Cmd =
{
  NULL: 0,
  READ: 1,
  WRITE: 2,
};
var Elf64_Half  = ref.types.uint16;
var Elf64_Word  = ref.types.uint32;
var Elf64_Xword = ref.types.uint64;
var Elf64_Addr  = ref.types.uint64;
var Elf64_Off   = ref.types.uint64;
var Elf64_Shdr = Struct(
{
  'sh_name': Elf64_Word,
  'sh_type': Elf64_Word,
  'sh_flags': Elf64_Xword,
  'sh_addr': Elf64_Addr,
  'sh_offset': Elf64_Off,
  'sh_size': Elf64_Xword,
  'sh_link': Elf64_Word,
  'sh_info': Elf64_Word,
  'sh_addralign': Elf64_Xword,
  'sh_entsize': Elf64_Xword
});
var GElf_Shdr = Elf64_Shdr;
var GElf_Shdr_p = ref.refType(GElf_Shdr);
var SHT_NULL = 0;
var SHT_PROGBITS = 1;
var SHT_SYMTAB = 2;
var ELF_T_BYTE = 0;
var ELF_T_ADDR = 1;
var ELF_T_DYN = 2;
var ELF_T_EHDR = 3;
var ELF_T_HALF = 4;
var ELF_T_OFF = 5;
var ELF_T_PHDR = 6;
var ELF_T_RELA = 7;
var ELF_T_REL = 8;
var ELF_T_SHDR = 9;
var ELF_T_SWORD = 10;
var ELF_T_SYM = 11;
var ELF_T_WORD = 12;
var ELF_T_VDEF = 13;
var ELF_T_VNEED = 14;
var ELF_T_SXWORD = 15;
var ELF_T_XWORD = 16;
var ELF_T_SYMINFO = 17;
var ELF_T_NOTE = 18;
var ELF_T_MOVE = 19;
var ELF_T_MOVEP = 20;
var ELF_T_CAP = 21;
var ELF_T_NUM = 22;
var Elf_Data = Struct(
{
  d_buf: ref.refType('void'),
  d_type: 'int',
  d_size: size_t,
  d_off: off_t,
  d_align: size_t,
  d_version: ref.types.uint32
});
var Elf_Data_p = ref.refType(Elf_Data);
var Elf64_Sym = Struct(
{
  st_name: Elf64_Word,
  st_info: ref.types.uint8,
  st_other: ref.types.uint8,
  st_shndx: Elf64_Half,
  st_value: Elf64_Addr,
  st_size: Elf64_Xword
});
var GElf_Sym = Elf64_Sym;
var GElf_Sym_p = ref.refType(GElf_Sym);
var SHN_UNDEF = 0;
var STT_NOTYPE = 0;
var STT_OBJECT = 1;
var STT_FUNC = 2;
var libelf = ffi.Library('libelf', {
  'elf_version': [unsigned, [unsigned]],
  'elf_begin': [Elf_p, ['int', 'int', Elf_p]],
  'elf_nextscn': [Elf_Scn_p, [Elf_p, Elf_Scn_p]],
  'gelf_getshdr': [GElf_Shdr_p, [Elf_Scn_p, GElf_Shdr_p]],
  'elf_getdata': [Elf_Data_p, [Elf_Scn_p, Elf_Data_p]],
  'gelf_getsym': [GElf_Sym_p, [Elf_Data_p, 'int', GElf_Sym_p]],
  'elf_strptr': ['string', [Elf_p, size_t, size_t]],
});
//libelf macros
function ELF64_ST_TYPE(info)
{
  return info & 0xf;
}
var GELF_ST_TYPE = ELF64_ST_TYPE;

if (libelf.elf_version(EV_CURRENT) == EV_NONE)
{
  throw new Error("libelf version mismatch");
}

//assuming single threaded, so ok to only have one of these
var lnameBuffer = new Buffer(ref.types.char.size * 256);
function get_lname(fp, id_t)
{
  var size = libctf.ctf_type_lname(fp, id_t, lnameBuffer, lnameBuffer.length);
  assert(size >= 0 && size < lnameBuffer.length);
  return lnameBuffer.toString('utf8', 0, size);
}

function load_stuff(lib_name, cb)
{
  //TODO: a better way to resolve libary names to paths
  var libPath = "/usr/lib/" + lib_name + ".so";

  var rc = new Buffer(ref.types.int.size);
  var fp = libctf.ctf_open(libPath, rc);

  if (fp.isNull())
  {
    process.nextTick(function()
    {
      cb('failed to ctf_open: ' + ref.get(rc, 0, ref.types.int));
    });
    return;
  }
  else
  {
/*
    var myTypeVisitor = ffi.Callback('int', [ctf_id_t, void_p], function (id_t, state) {
      //console.log('type: ' + id_t + ': ' + get_lname(state, id_t));
      return 0;
    });
    libctf.ctf_type_iter(fp, myTypeVisitor, fp);
*/
  }

  fs.open(libPath, "r", function (err, fd)
  {
    if (err)
    {
      cb(err);
      return;
    }

    var elf = libelf.elf_begin(fd, Elf_Cmd.READ, ref.NULL);
    if (elf.isNull())
    {
      fs.closeSync(fd); //TODO: see if anyone cares about closeSync
      cb("Failed to open.");
      return;
    }

    var foundSection = false;
    var scn = ref.NULL;
    var shdr = new GElf_Shdr;
    while (!(scn = libelf.elf_nextscn(elf, scn)).isNull())
    {
      if (libelf.gelf_getshdr(scn, shdr.ref()).isNull())
      {
        cb("Failed to read section.");
        return;
      }
      if (shdr.sh_type == SHT_SYMTAB)
      {
        foundSection = true;
        break;
      }
    }

    if (!foundSection)
    {
      cb("Failed to find symbol table.");
      return;
    }

    var data = libelf.elf_getdata(scn, ref.NULL);
    var count = shdr.sh_size / shdr.sh_entsize;

    console.log("count: " + count);
    for (var ii = 0; ii < count; ++ii)
    {
      var sym = new GElf_Sym;
      if (libelf.gelf_getsym(data, ii, sym.ref()).isNull())
      {
        cb("Failed to gelf_getsym.");
        return;
      }
      if (GELF_ST_TYPE(sym.st_info) != STT_FUNC)
        continue;
      if (sym.st_shndx == SHN_UNDEF)
        continue;

      var funcName = libelf.elf_strptr(elf, shdr.sh_link, sym.st_name);
      console.log(funcName);
    }

    //TODO: clean up fp and fd in all error conditions
    fs.closeSync(fd);
    libctf.ctf_close(fp);
  });
}

load_stuff("libzpool", function (err, stuff)
{
  if (err)
    throw err;
  console.log("worked!");
});

console.log("end of file");

