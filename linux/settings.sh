#!@shell@
# SPDX-License-Identifier: MIT
# The @title@ voice's own settings, those that a screen reader has no name for.
#   @command@-settings                  lists them and what they are now
#   @command@-settings SETTING VALUE    changes one; it is heard at once
#   @command@-settings --help           says the rest
exec "@out@/bin/sd_@module@" --settings "$@"
