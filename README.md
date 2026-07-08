# HTTP Stress Tester

一个基于 C++17 和 libcurl 的简单 HTTP/HTTPS 并发压测工具。

## 构建

```bash
cmake -S . -B build
cmake --build build
```

系统需要安装 CMake 和 libcurl 开发库。

## 使用

```bash
# 1000 次 GET 请求，50 并发
./build/http_stress -u https://example.com/api -n 1000 -c 50

# JSON POST 请求
./build/http_stress \
  -u http://127.0.0.1:8080/api/orders \
  -n 5000 -c 100 -X POST \
  -H 'Content-Type: application/json' \
  -H 'Authorization: Bearer TOKEN' \
  -d '{"product_id":123,"quantity":1}' \
  -t 3000
```

### 从文件读取请求参数

参数文件必须是原始请求体，例如 JSON 文件。URL 和请求方式仍由命令行指定：

```bash
./build/http_stress \
  -u http://127.0.0.1/v1/api/order/create \
  -X POST \
  --data-file body.json \
  --unique-prefix 202606026 \
  --unique-start 1 \
  -H 'Content-Type: application/json' \
  -n 1000 -c 50
```

`unique_id` 不是必填字段。不需要它时，参数文件中可以不包含该字段，也不需要传 `--unique-prefix`。当指定 `--unique-prefix` 且参数中存在 `unique_id` 时，程序会替换该 JSON 字符串字段；请求体也可以写成 `"unique_id": "{{unique_id}}"`，使替换位置更明确。若字段不存在，请求体将保持不变。

请求体还支持 `{{request_id}}`，它会替换为从 1 开始的请求序号。同一个请求体中可以出现多次，当前请求内的所有占位符都会替换为相同序号。例如：

```json
{
  "request_id": "{{request_id}}",
  "trace_id": "stress-{{request_id}}"
}
```

### 使用 HTTP 代理

通过 `--proxy`（或 `-x`）设置代理：

```bash
./build/http_stress \
  -u http://127.0.0.1/v1/api/order/create \
  -X POST --data-file example.txt \
  --proxy http://127.0.0.1:8080 \
  -H 'Content-Type: application/json' \
  -n 1000 -c 50
```

HTTPS 目标也可以使用 HTTP 代理，libcurl 会通过 CONNECT 隧道建立连接。

成功请求定义为：无网络错误，且 HTTP 状态码为 2xx 或 3xx。程序输出请求吞吐量、成功率、状态码分布及 p50/p90/p95/p99 延迟。

请只对自己拥有或已获得授权的接口进行压测，并先在测试环境从较低并发开始。
