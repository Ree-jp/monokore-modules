FROM oven/bun:1.3-alpine
WORKDIR /app
COPY package.json server.ts rules.ts ./
COPY public ./public
RUN mkdir /data && chown bun:bun /data
VOLUME /data
USER bun
ENV PORT=8787 DATA_DIR=/data
EXPOSE 8787
HEALTHCHECK --interval=30s --timeout=3s --start-period=5s CMD wget -qO /dev/null http://127.0.0.1:8787/ || exit 1
CMD ["bun", "server.ts"]
