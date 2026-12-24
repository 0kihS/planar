{ runCommand
, binutils
, planar
}:

runCommand "planar-installed-linkage" {
  nativeBuildInputs = [ binutils ];
} ''
  test -x ${planar}/bin/planar
  test -x ${planar}/bin/planarctl
  test -f ${planar}/lib/libscenefx-0.5.so
  test ! -e ${planar}/bin/.planar-wrapped
  test ! -e ${planar}/bin/.planarctl-wrapped

  readelf -d ${planar}/bin/planar > planar.dynamic
  grep -F 'Shared library: [libscenefx-0.5.so]' planar.dynamic
  grep -F '${planar}/lib' planar.dynamic
  if grep -F 'not found' <(ldd ${planar}/bin/planar); then
    echo "installed planar has unresolved shared libraries" >&2
    exit 1
  fi
  ldd ${planar}/bin/planar | grep -F \
    'libscenefx-0.5.so => ${planar}/lib/libscenefx-0.5.so'

  ${planar}/bin/planarctl --help >/dev/null 2>&1
  touch $out
''
