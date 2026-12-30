# Kbuild exports KERNELVERSION to the target and host drivers. Select the
# corresponding GNU header branches while retaining Haya's own identity.
dialect=${HAYA_GNU_DIALECT:-}
if [[ -z $dialect ]]; then
    case ${KERNELVERSION:-} in
        6.18|6.18.*) dialect=8.1 ;;
        *) dialect=5.1 ;;
    esac
fi
case $dialect in
    5.1|8.1) flags=(-D__GNUC__="${dialect%.*}" -D__GNUC_MINOR__="${dialect#*.}" -D__GNUC_PATCHLEVEL__=0) ;;
    *) echo 'Expected HAYA_GNU_DIALECT=5.1 or 8.1' >&2; exit 2 ;;
esac
