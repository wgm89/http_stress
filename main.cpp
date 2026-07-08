#include <curl/curl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

struct Options {
  std::string url;
  std::string method = "GET";
  std::string data;
  std::string data_file;
  std::string unique_prefix;
  std::string proxy;
  std::size_t unique_start = 1;
  std::vector<std::string> headers;
  std::size_t requests = 1000;
  std::size_t concurrency = 10;
  long timeout_ms = 5000;
  bool insecure = false;
};

struct Result {
  double latency_ms;
  CURLcode curl_code;
  long http_code;
};

[[noreturn]] void usage(const char* program, int code) {
  std::ostream& out = code == 0 ? std::cout : std::cerr;
  out << "Usage: " << program << " --url URL [options]\n"
      << "  -u, --url URL          Target URL (required)\n"
      << "  -n, --requests N       Total requests (default: 1000)\n"
      << "  -c, --concurrency N    Worker threads (default: 10)\n"
      << "  -X, --method METHOD    HTTP method (default: GET)\n"
      << "  -d, --data BODY        Request body\n"
      << "      --data-file FILE   Read request body from a file\n"
      << "      --unique-prefix P  Set unique_id to prefix + incrementing number\n"
      << "      --unique-start N   First incrementing number (default: 1)\n"
      << "  -x, --proxy URL        HTTP/HTTPS proxy, e.g. http://127.0.0.1:8080\n"
      << "  -H, --header HEADER    Header; may be repeated\n"
      << "  -t, --timeout MS       Per-request timeout (default: 5000)\n"
      << "  -k, --insecure         Disable TLS certificate verification\n"
      << "  -h, --help             Show this help\n";
  std::exit(code);
}

std::string read_file(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) throw std::runtime_error("cannot open file: " + path);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void replace_all(std::string& text, const std::string& placeholder, const std::string& value) {
  std::size_t pos = 0;
  while ((pos = text.find(placeholder, pos)) != std::string::npos) {
    text.replace(pos, placeholder.size(), value);
    pos += value.size();
  }
}

std::string request_body(const Options& o, std::size_t request_id) {
  std::string body = o.data;
  replace_all(body, "{{request_id}}", std::to_string(request_id + 1));
  if (o.unique_prefix.empty()) return body;
  const std::string unique = o.unique_prefix + std::to_string(o.unique_start + request_id);
  const std::string placeholder = "{{unique_id}}";
  if (body.find(placeholder) != std::string::npos) {
    replace_all(body, placeholder, unique);
    return body;
  }
  const auto key = body.find("\"unique_id\"");
  if (key == std::string::npos) return body;
  const auto colon = body.find(':', key + 11);
  const auto quote_begin = body.find('"', colon == std::string::npos ? key + 11 : colon + 1);
  const auto quote_end = body.find('"', quote_begin == std::string::npos ? key + 11 : quote_begin + 1);
  if (quote_begin == std::string::npos || quote_end == std::string::npos)
    throw std::runtime_error("unique_id must be a JSON string");
  body.replace(quote_begin + 1, quote_end - quote_begin - 1, unique);
  return body;
}

std::size_t parse_size(const std::string& value, const char* name) {
  std::size_t pos = 0;
  unsigned long long n = 0;
  try { n = std::stoull(value, &pos); } catch (...) {
    throw std::runtime_error(std::string("invalid ") + name + ": " + value);
  }
  if (pos != value.size() || n == 0) {
    throw std::runtime_error(std::string(name) + " must be a positive integer");
  }
  return static_cast<std::size_t>(n);
}

Options parse_args(int argc, char** argv) {
  Options o;
  auto next = [&](int& i, const char* flag) -> std::string {
    if (++i >= argc) throw std::runtime_error(std::string("missing value for ") + flag);
    return argv[i];
  };
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-u" || arg == "--url") o.url = next(i, arg.c_str());
    else if (arg == "-n" || arg == "--requests") o.requests = parse_size(next(i, arg.c_str()), "requests");
    else if (arg == "-c" || arg == "--concurrency") o.concurrency = parse_size(next(i, arg.c_str()), "concurrency");
    else if (arg == "-X" || arg == "--method") o.method = next(i, arg.c_str());
    else if (arg == "-d" || arg == "--data") o.data = next(i, arg.c_str());
    else if (arg == "--data-file") o.data_file = next(i, arg.c_str());
    else if (arg == "--unique-prefix") o.unique_prefix = next(i, arg.c_str());
    else if (arg == "--unique-start") o.unique_start = parse_size(next(i, arg.c_str()), "unique-start");
    else if (arg == "-x" || arg == "--proxy") o.proxy = next(i, arg.c_str());
    else if (arg == "-H" || arg == "--header") o.headers.push_back(next(i, arg.c_str()));
    else if (arg == "-t" || arg == "--timeout") o.timeout_ms = static_cast<long>(parse_size(next(i, arg.c_str()), "timeout"));
    else if (arg == "-k" || arg == "--insecure") o.insecure = true;
    else if (arg == "-h" || arg == "--help") usage(argv[0], 0);
    else throw std::runtime_error("unknown option: " + arg);
  }
  if (!o.data_file.empty()) {
    if (!o.data.empty()) throw std::runtime_error("--data and --data-file cannot be used together");
    o.data = read_file(o.data_file);
  }
  if (o.url.empty()) throw std::runtime_error("--url is required");
  o.concurrency = std::min(o.concurrency, o.requests);
  std::transform(o.method.begin(), o.method.end(), o.method.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return o;
}

size_t discard_body(char*, size_t size, size_t count, void*) { return size * count; }

double percentile(const std::vector<double>& sorted, double p) {
  if (sorted.empty()) return 0;
  const double index = p * static_cast<double>(sorted.size() - 1);
  const auto lo = static_cast<std::size_t>(index);
  const auto hi = std::min(lo + 1, sorted.size() - 1);
  return sorted[lo] + (sorted[hi] - sorted[lo]) * (index - static_cast<double>(lo));
}

int main(int argc, char** argv) {
  Options options;
  try { options = parse_args(argc, argv); }
  catch (const std::exception& e) { std::cerr << "Error: " << e.what() << "\n\n"; usage(argv[0], 1); }

  if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
    std::cerr << "Failed to initialize libcurl\n";
    return 2;
  }

  std::atomic<std::size_t> next_request{0};
  std::vector<std::vector<Result>> thread_results(options.concurrency);
  std::mutex start_mutex;
  std::condition_variable start_cv;
  bool start = false;
  std::vector<std::thread> workers;

  for (std::size_t id = 0; id < options.concurrency; ++id) {
    workers.emplace_back([&, id] {
      CURL* curl = curl_easy_init();
      curl_slist* headers = nullptr;
      for (const auto& h : options.headers) headers = curl_slist_append(headers, h.c_str());
      if (!curl) return;
      curl_easy_setopt(curl, CURLOPT_URL, options.url.c_str());
      curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, options.method.c_str());
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_body);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, options.timeout_ms);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
      if (!options.proxy.empty()) curl_easy_setopt(curl, CURLOPT_PROXY, options.proxy.c_str());
      if (options.insecure) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
      }
      {
        std::unique_lock<std::mutex> lock(start_mutex);
        start_cv.wait(lock, [&] { return start; });
      }
      auto& results = thread_results[id];
      results.reserve((options.requests + options.concurrency - 1) / options.concurrency);
      while (true) {
        const std::size_t request_id = next_request.fetch_add(1, std::memory_order_relaxed);
        if (request_id >= options.requests) break;
        const std::string body = request_body(options, request_id);
        if (!body.empty()) {
          curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
          curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
        }
        const auto begin = Clock::now();
        const CURLcode rc = curl_easy_perform(curl);
        const auto end = Clock::now();
        long http_code = 0;
        if (rc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        results.push_back({std::chrono::duration<double, std::milli>(end - begin).count(), rc, http_code});
      }
      curl_slist_free_all(headers);
      curl_easy_cleanup(curl);
    });
  }

  const auto wall_begin = Clock::now();
  {
    std::lock_guard<std::mutex> lock(start_mutex);
    start = true;
  }
  start_cv.notify_all();
  for (auto& worker : workers) worker.join();
  const double wall_seconds = std::chrono::duration<double>(Clock::now() - wall_begin).count();
  curl_global_cleanup();

  std::vector<double> latencies;
  std::map<long, std::size_t> status_counts;
  std::map<CURLcode, std::size_t> error_counts;
  std::size_t success = 0;
  for (const auto& group : thread_results) for (const auto& r : group) {
    latencies.push_back(r.latency_ms);
    if (r.curl_code != CURLE_OK) ++error_counts[r.curl_code];
    else {
      ++status_counts[r.http_code];
      if (r.http_code >= 200 && r.http_code < 400) ++success;
    }
  }
  std::sort(latencies.begin(), latencies.end());
  const double average = latencies.empty() ? 0 : std::accumulate(latencies.begin(), latencies.end(), 0.0) / latencies.size();
  std::cout << std::fixed << std::setprecision(2)
            << "\nSummary\n"
            << "  Requests:    " << latencies.size() << "\n"
            << "  Successful:  " << success << " (" << (latencies.empty() ? 0 : 100.0 * success / latencies.size()) << "%)\n"
            << "  Duration:    " << wall_seconds << " s\n"
            << "  Throughput:  " << (wall_seconds == 0 ? 0 : latencies.size() / wall_seconds) << " req/s\n"
            << "  Latency avg: " << average << " ms\n"
            << "  Latency p50: " << percentile(latencies, .50) << " ms\n"
            << "  Latency p90: " << percentile(latencies, .90) << " ms\n"
            << "  Latency p95: " << percentile(latencies, .95) << " ms\n"
            << "  Latency p99: " << percentile(latencies, .99) << " ms\n";
  std::cout << "\nHTTP status codes:\n";
  for (const auto& [code, count] : status_counts) std::cout << "  " << code << ": " << count << "\n";
  if (!error_counts.empty()) {
    std::cout << "\nTransport errors:\n";
    for (const auto& [code, count] : error_counts) std::cout << "  " << curl_easy_strerror(code) << ": " << count << "\n";
  }
  return success == latencies.size() ? 0 : 3;
}
