# Visual ZFS

This program aims to be a visual version of the Open ZFS `zdb` command line utility.
That is, it visualizes various on-disk data structures that the ZFS file system uses.
The goal is give you a pointy-clicky way to better understand how ZFS organizes data.
It focuses on the DMU layer in ZFS and the data structures the DNodes contain.
This has a tree like structure that is amenable for
display in a web browser and a lot of details can be gleaned from this.

See a live version of this program running at https://visual-zfs.awise.us/.
This includes the test pools checked into this repository as well as the boot pool (`bpool`)
and root pool (`rpool`) of a fresh Ubuntu 26.04 install.

NOTE: this file is 100% human written, but the rest of the repo largely is not.

## Architecture

There is a Rust backend that provides an API and a TypeScript frontend that
implements the GUI. The backend links against the `libzpool` library from ZFS,
so it should have feature parity with `zdb`, at least in teams of what things
it can potentially decode. A layer of C code exists to adapt the `libzpool` interfaces
to be more amenable to consume using the `bindgen` crate.
The backend uses Oxcide Computer's lovely
[dropshot crate](https://docs.rs/dropshot/latest/dropshot/) to define the REST API
and generate an OpenAPI spec.

The frontend uses the `openapi-typescript` package to generate a client from the
OpenAPI spec. The `openapi-fetch` package provides the fetching, TanStack Query
provides state management of the fetches, and the GUI is implemented using React.

Note that currently this program only works on Ubuntu 26.04. This is because it
links against the system's copy of `libzpool`. This was done for expediency and
in the long term I would like to make this run on other linux distributions and
operating systems.

The visual-zfs.awise.us site is deployed as a Google Cloud Run service.
The zpool images are stored in a Google Cloud Storage bucket and mounted
as a file system within the container.

## TODOs

This project was almost entirely constructed using LLM-coding agents[^1].
I directed the broad architecture, but left the details to the coding agent[^2].
I'm mostly happy with how it turned out, but there are a
number of aesthetic issues both in the code as well as in the product that I would
like to improve:

* Some of the GUI components are used on multiple screens. I need to make the UI
  more coherent and less redundant.
* Investigate way there is so much `fprintf`-ing of JSON in the `zpool-sys` crate.
  Ideally all of the JSON serialization would be taken care of at the Rust layer.
* The way System Attributes (SA, the thing that contains things like mode a ctime for files)
  is decoded and displayed in the GUI is gross. A bunch of properties are hard-coded.
  Instead it should have a more generic way of expressing properties,
  just like the underlying SA format supports.
* Improve the binary size and compile time of the server crate. One thing I noticed
  is the `dropshot` crate lakes a way to turn of `rustls` support. There are probably
  other features in that crate that can be made optional.
* Fix the missing header problem in the upstream Ubuntu package. Currently we require
  our checkout of zfs for a header that they missed.

There are a variety of ZFS features that I lack visualizations for. An incomplete list:

* `objset_phys_t` - there is not much in it and some of whats in it is exposed as virtual dnodes numbered -1 through -3.
* `blkptr_t` - it would be cool if we could display the physical layout of bytes in a block pointer, like the diagrams in `spa.h`.
* `dnode_phys_t` - similarly to the above two, it would be nice to see how the bytes are physically laid out.
* `znode_phys_t` - for really old pools.

## History

I first [prototyped this in 2014](https://github.com/AustinWise/visual-zfs/tree/old-vzfs)
in JavaScript. The idea was to learn JavaScript through this project and eventually
run this on SmartOS. I made some progress directly binding against `libzpool`
using the `ffi` package and writing some code to interface with illumos's `libctf`
library for type information. The idea was I would write a binding generator
that would generate all the bindings. JavsScript was a bad fit for systems programming,
had no strong typing (TypeScript 1.0 came out after I started my project),
and hand-writing bindings was verious tedious and error prone.

I also have a program that I started writing in 2012 called
[ZfsSharp](https://github.com/AustinWise/ZfsSharp). As the name suggests, it is
a C# implementation of some parts of ZFS. It was much more successful, as I've been
able to decode a variety of zpool features and extract data from disk images.
However since it is a completely independent implementation of ZFS features,
it lags behind the official ZFS implementation in terms of features and correctness.
Building this project on top of that foundation would be a maintenance burden.

I'm also writing a [description of the ZFS format](https://github.com/AustinWise/zfs-on-disk-format),
but that's not yet publicly available.

I guess was I'm trying to say I feel like I understand ZFS enough to know that this
tool provides a useful view of ZFS data-structures, even if I did not hand write
this code.

## Footnotes

[^1]: Antigravity with various Gemini 4 models, in the unlikely case you care.

[^2]: Whether or not I not this project deserves to be derided as
      [goon-coded](https://gooncode.dev/) is a question I will not be answering.
