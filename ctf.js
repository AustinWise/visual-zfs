var ref = require('ref');
var ffi = require('ffi');
var assert = require('assert');
var Struct = require('ref-struct');
var fs = require('fs');

var void_p = ref.refType('void');
var ctf_file_t_p = void_p;
var int_p = ref.refType('int');
var ctf_id_t = ref.types.long;
var ssize_t = ref.types.long; //TODO: find a better way of getting this size
var char_p = ref.refType('char');
var function_p = void_p; //TODO: find a better way to represent function pointers in ffi.Library

var libctf = ffi.Library('libctf', {
  'ctf_open': [ctf_file_t_p, ['string', int_p]],
  'ctf_close': ['void', [ctf_file_t_p]],
  'ctf_type_lname': [ssize_t, [ctf_file_t_p, ctf_id_t, char_p, ref.types.size_t]],
  'ctf_type_iter': ['int', [ctf_file_t_p, function_p, void_p]]
});

//assuming single threaded, so ok to only have one of these
var lnameBuffer = new Buffer(ref.types.char.size * 256);
function get_lname(fp, id_t)
{
  var size = libctf.ctf_type_lname(fp, id_t, lnameBuffer, lnameBuffer.length);
  assert(size >= 0 && size < lnameBuffer.length);
  return lnameBuffer.toString('utf8', 0, size);
}

var rc = new Buffer(ref.types.int.size);
var fp = libctf.ctf_open('/usr/lib/libzpool.so', rc);

if (fp.isNull())
{
  console.log('failed to open: ' + ref.get(rc, 0, ref.types.int));
}
else
{
  console.log('test: ', get_lname(fp, 6));
  var myTypeVisitor = ffi.Callback('int', [ctf_id_t, void_p], function (id_t, state) {
    console.log('type: ' + id_t + ': ' + get_lname(state, id_t));
    return 0;
  });
  libctf.ctf_type_iter(fp, myTypeVisitor, fp);
  libctf.ctf_close(fp);
}


