ARG NODE_IMAGE=node:22-alpine
# nginx-unprivileged: runs as the nginx user (uid 101) listening on 8080
# (unprivileged port). nginx.conf was switched to listen 8080 in step; the
# host port mapping stays 8080:8080.
ARG NGINX_IMAGE=nginxinc/nginx-unprivileged:alpine

FROM ${NODE_IMAGE} AS build
WORKDIR /app

ARG NPM_REGISTRY=
RUN if [ -n "$NPM_REGISTRY" ]; then npm config set registry "$NPM_REGISTRY"; fi

COPY package.json pnpm-lock.yaml ./
# corepack occasionally cannot reach registry.npmjs.org (deployment failures
# on 2026-11-11), so retry as a fallback
RUN corepack enable && for i in 1 2 3; do \
      corepack prepare pnpm@9 --activate && break; \
      [ "$i" -lt 3 ] && sleep 10; \
    done && pnpm --version
RUN for i in 1 2 3; do \
      pnpm install --no-frozen-lockfile --ignore-scripts && break; \
      [ "$i" -lt 3 ] && sleep 10; \
    done

COPY . .
RUN pnpm run postinstall
RUN pnpm run build

FROM ${NGINX_IMAGE} AS runtime
COPY nginx.conf /etc/nginx/conf.d/default.conf
COPY --from=build /app/dist/ /usr/share/nginx/html/

EXPOSE 8080
