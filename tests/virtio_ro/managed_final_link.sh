#!/bin/sh
# The managed-host-clock-24 kernel and its guest manager have been retired.
# A standalone PMM proof cannot certify that historical managed image.
echo 'SKIP: managed-host-clock-24 link proof requires the retired Linux guest manager' >&2
exit 77
