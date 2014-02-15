var ref = require('ref');
var ffi = require('ffi');
var assert = require('assert');
var Struct = require('ref-struct');
var fs = require('fs');

var intPtr = ref.refType('int');

var libc = ffi.Library('libc', {
  'fdopen': [ 'pointer', [ 'int', 'string' ] ],
  'fclose': [ 'int', [ 'pointer' ] ],
  'pipe':   [ 'int', [ intPtr ] ]
});

var libnvpair = ffi.Library('libnvpair', {
  'dump_nvlist': [ 'void', [ 'pointer', 'int' ] ],
  'nvlist_print_json': [ 'int', [ 'pointer', 'pointer' ] ]
});

function readNvListIntoJson(nvlist_ptr, data_cb) {
  var fdBuf = new Buffer(ref.types.int.size * 2);
  assert(libc.pipe(fdBuf) == 0);
  var fdRead = ref.get(fdBuf, 0, ref.types.int);
  var fdWrite = ref.get(fdBuf, ref.types.int.size, ref.types.int);

  var fp = libc.fdopen(fdWrite, 'w');
  assert(!fp.isNull());
  libnvpair.nvlist_print_json.async(fp, nvlist_ptr, function (err, rc) {
    if (err) throw err;
    assert(rc == 0);
    assert(0 == libc.fclose(fp));
  });

  var myJson = '';

  var readStream = fs.createReadStream('', { fd: fdRead });
  readStream.on('data', function (chunk) {
    myJson += chunk;
  });
  readStream.on('end', function () {
    try {
      var parsedJson = JSON.parse(myJson);
      data_cb(null, parsedJson);
    } catch (er) {
      data_cb(er);
    }
  });
}

var stringPtr = ref.refType(ref.types.CString); //char**

var importargs = Struct({
  'path': 'pointer', //TODO: figure out how to make this a char**
  'paths': 'int',
  'poolname': 'pointer',
  'guid': 'uint64',
  'cachefile': 'pointer',
  'can_be_active': 'int',
  'unique': 'int',
  'exists': 'int'
});
var importargs_ptr = ref.refType(importargs);

var libzfs = ffi.Library('libzfs', {
  'libzfs_init': [ 'pointer', [ ] ],
  'libzfs_fini': [ 'void', [ 'pointer' ] ],

  'zpool_search_import': [ 'pointer', [ 'pointer', importargs_ptr ] ]
});

var FREAD = 0x1;

var libzpool = ffi.Library('libzpool', {
  'kernel_init': [ 'void', [ 'int' ] ],
  'kernel_fini': [ 'void', [ ] ]
});

libzpool.kernel_init(FREAD);
var g_zfs = libzfs.libzfs_init();
assert(!g_zfs.isNull());

//TODO: parse command line args to get the vdevs
var poolFile = process.cwd();

var args = new importargs();
args.paths = 1;
args.path = ref.allocCString(poolFile, 'ascii').ref();
args.poolname = null;
args.guid = 0;
args.cachefile = null;
args.can_be_active = 1;
args.unique = 0;
args.exists = 0;

var ret = libzfs.zpool_search_import(g_zfs, args.ref());
if (!ret.isNull())
{
  readNvListIntoJson(ret, function (err, someJson) {
    console.log(someJson);
  });
//libnvpair.dump_nvlist(ret, 0);
}
else
{
  console.log('null');
}

process.on('exit', function(code) {
  libzfs.libzfs_fini(g_zfs);
  libzpool.kernel_fini();
});


