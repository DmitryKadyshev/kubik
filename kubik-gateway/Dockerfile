FROM node:24-bookworm-slim
WORKDIR /app
COPY kubik-gateway/package.json kubik-gateway/package.json
RUN cd kubik-gateway && npm install --omit=dev --ignore-scripts --no-audit && cd .. && ln -s kubik-gateway/node_modules node_modules
COPY openclaw-kubik/src openclaw-kubik/src
COPY openclaw-kubik/package.json openclaw-kubik/package.json
COPY kubik-gateway/src kubik-gateway/src
RUN mkdir -p /data /config && chown node:node /data /config && chmod 700 /data
USER node
ENTRYPOINT ["node","/app/kubik-gateway/src/main.js"]
CMD ["serve"]
