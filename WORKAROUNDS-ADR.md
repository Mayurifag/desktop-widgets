# Temporary dependency fixes

## GLib string ownership

GLib 2.90.0 through 2.90.3 clear the local `new_str` parameter after
`g_set_str_take` transfers ownership. The assignment has no effect.
Cppcheck 2.23.0 reports `uselessAssignmentPtrArg` in `glib/gstrfuncs.h`.

`widgets/native/Makefile` applies `glib-set-str-take.patch` to a build
copy of that header when it contains the assignment. The compiler,
Cppcheck and Clang analysis all use that copy.

When supported GLib packages drop the assignment, remove the patch,
the Makefile rule and the `patch` requirement in `widgets/native/BUILD.md`.
Run `make check` from a clean `widgets/native/` tree with the system header.
