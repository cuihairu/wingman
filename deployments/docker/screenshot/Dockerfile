# Headless chromium for Wingman deployment-record screenshots (built and pushed to GHCR by
# the build-screenshot job in deploy-server.yml)
#
# Selection history (2026-10-03):
#   - chromedp/headless-shell (stripped-down 151/153 builds): zygote crashes on kernel 7.0
#     (GPU process launch failed error_code=1002); even about:blank hangs — dropped;
#   - mcr playwright (full chromium): 2.5GB image; the deploy host's bandwidth to mcr
#     cannot finish the pull in 1500s, screenshot steps failed in a row — dropped;
#   - this image: alpine + chromium + CJK fonts, a few hundred MB after push, near-instant
#     pull from GHCR on the same host.
#
# Version pins: the alpine 3.20 repo is frozen and chromium is pinned to 131.x; when
# upgrading, update the build-screenshot image tag in deploy-server.yml in lockstep.
FROM alpine:3.20
# The self-hosted runner's index pulls from dl-cdn occasionally hit SSL breaks (when the
# main index stream stalls, chromium's main-repo dependencies all fail with "no such
# package"; 2026-10-09 build-screenshot failed repeatedly); switched to a stable domestic
# mirror plus a retry fallback (after 3 failures the apk info check still marks it failed)
RUN sed -i 's|https://dl-cdn.alpinelinux.org|https://mirrors.tuna.tsinghua.edu.cn|g' /etc/apk/repositories \
 && for i in 1 2 3; do \
      apk add --no-cache chromium font-noto-cjk && break; \
      [ "$i" -lt 3 ] && sleep 10; \
    done && apk info -e chromium font-noto-cjk
# Full chromium (not headless-shell) needs an explicit --headless, and running as root in
# the container needs --no-sandbox — both flags are passed in by the screenshot command in
# the deploy workflow
ENTRYPOINT ["/usr/bin/chromium-browser"]
