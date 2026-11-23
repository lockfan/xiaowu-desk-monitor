FROM node:24-bookworm-slim AS build
WORKDIR /app
COPY package.json package-lock.json ./
COPY h5 ./h5
RUN npm ci --no-audit --no-fund && npm run build

FROM node:24-bookworm-slim
ENV NODE_ENV=production MSP_HTTP_PORT=8081
WORKDIR /app
COPY --from=build /app/h5/dist ./h5/dist
COPY tools ./tools
COPY services ./services
USER node
EXPOSE 8081
CMD ["node", "tools/serve-phone.mjs"]
