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

var nvlistPtr = ref.refType('void');
var nvlistPtrPtr = ref.refType(nvlistPtr);
var libnvpair = ffi.Library('libnvpair', {
  'nvlist_next_nvpair': [ nvlistPtr, [ nvlistPtr, nvlistPtr ] ],
  'nvpair_name': [ 'string', [ nvlistPtr ] ],
  'nvpair_value_nvlist': [ 'int', [ nvlistPtr, nvlistPtrPtr ] ],

  // TODO: according to the header files these are "private" to Solaris.  Figure out how stable these are.
  'dump_nvlist': [ 'void', [ 'pointer', 'int' ] ],
  'nvlist_print_json': [ 'int', [ 'pointer', 'pointer' ] ]
});

function readNvListIntoJson(nvlist_ptr, data_cb) {
  //TODO: there has got to be a beter way to create and use an int array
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

var ZFS_IMPORT_NORMAL = 0x0,
    ZFS_IMPORT_VERBATIM = 0x1,
    ZFS_IMPORT_ANY_HOST = 0x2,
    ZFS_IMPORT_MISSING_LOG = 0x4,
    ZFS_IMPORT_ONLY = 0x8;

var DMU_OST_NONE = 0,
    DMU_OST_META = 1,
    DMU_OST_ZFS = 2,
    DMU_OST_ZVOL = 3,
    DMU_OST_OTHER = 4,
    DMU_OST_ANY = 5,
    DMU_OST_NUMTYPES = 6;
var libzpool = ffi.Library('libzpool', {
  'kernel_init': [ 'void', [ 'int' ] ],
  'kernel_fini': [ 'void', [ ] ],

  // spa.h
  'spa_import': [ 'int', [ 'string', nvlistPtr, nvlistPtr, 'uint64' ] ]

  // dmu.h
});

libzpool.kernel_init(FREAD);
var g_zfs = libzfs.libzfs_init();
assert(!g_zfs.isNull());

//TODO: allow the search directory and pool name to specified

var args = new importargs();
args.paths = 1;
args.path = ref.allocCString(process.cwd()).ref();
args.poolname = null;
args.guid = 0;
args.cachefile = null;
args.can_be_active = 1;
args.unique = 0;
args.exists = 0;

var foundPools = libzfs.zpool_search_import(g_zfs, args.ref());
if (!foundPools.isNull())
{
  //readNvListIntoJson(foundPools, function (err, someJson) {
  //  console.log(someJson);
  //});

  var elem = libnvpair.nvlist_next_nvpair(foundPools, ref.NULL);
  assert(!elem.isNull());
  var configp = ref.alloc(nvlistPtr);
  assert(0 == libnvpair.nvpair_value_nvlist(elem, configp));
  var poolName = libnvpair.nvpair_name(elem);
  console.log('pool name: ' + poolName);

  //libnvpair.dump_nvlist(configp.deref(), 0);

  if (0 != libzpool.spa_import(poolName, configp.deref(), ref.NULL, ZFS_IMPORT_MISSING_LOG)) {
    assert(0 == libzpool.spa_import(poolName, configp.deref(), ref.NULL, ZFS_IMPORT_VERBATIM));
  }



  console.log('done');
}
else
{
  console.log('null');
}

process.on('exit', function(code) {
  libzfs.libzfs_fini(g_zfs);
  libzpool.kernel_fini();
});


