#!/usr/bin/env python3
"""生成"真实形状"语料到 data/realworld/（不入库，按需生成）。

和 dev/gen_data.py 的差别：那边生成的是**基准语料**（同一形状放大到 MB 级，用来量吞吐），
这里生成的是**报文语料**——按真实 API/协议的字段结构造小文档，用来做对拍：

  1. github_issues.json   GitHub REST issues 列表（emoji + 中日韩、markdown 正文含引号与换行、
                          reactions、labels、milestone、nullable 字段）
  2. stripe_event.json    Stripe webhook 事件（深层 data.object、metadata 自由键、
                          card 对象、地址、整数分为单位、负金额退款）
  3. k8s_pod.json         Kubernetes Pod（apiVersion/kind、annotations 里塞长字符串、
                          env/resources/probes、conditions、podIP、时间戳）
  4. openapi_fragment.json  OpenAPI 片段（paths → schema 多层嵌套、$ref、enum、oneOf）
  5. npm_lock.json        package-lock（packages 以路径为键、integrity 长串、peer/dev/optional）
  6. prometheus.json      Prometheus query_range（resultType=matrix、values 是 [[float,"str"]]
                          这种混合数组，指标名带下划线与单位）
  7. elasticsearch.json   ES 搜索结果（_shards 嵌套、hits.total 是对象、_source 深嵌套、
                          aggregations buckets、took 整数）
  8. jwks.json            OIDC discovery + JWKS（base64url 含 '-' '_'、display_name 多语言）
  9. s3_list.json         S3 ListBucketResult（ETag 引号转义、Size 到 10^9、CommonPrefixes）
 10. order_webhook.json   电商订单回执（业务形态：分单位金额、CJK 地址、优惠、状态枚举、
                          雪花 ID 字符串）
 11. log_batch.json       可观测性日志批（float 时间戳、转义引号与换行、trace_id、
                          http 头对象、duration 浮点）
 12. config_deep.json     多层配置（12 层嵌套、数组套数组、null、布尔、
                          1e-7 / 6.02e23 / -0.0 / 2^53±1 / int64 上限 / uint64 上限）
 13. pretty.json          同样内容但 4 空格缩进（空白密集，压 read 路径的跳空白）
 14. big_string.json      单条 96KB 字符串（长串 + 少量转义）

所有文档都是合法 UTF-8 JSON，字段名与取值来自真实协议，不是随机树。
用法：python3 dev/gen_realworld.py          生成到 data/realworld/
      python3 dev/gen_realworld.py --list   只打印会生成哪些文件
"""
import json, os, random, sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "realworld")
rnd = random.Random(20270102)

HEX = "0123456789abcdef"


def hx(n):
    return "".join(rnd.choice(HEX) for _ in range(n))


def iso(day, sec):
    return "2026-12-%02dT%02d:%02d:%02dZ" % (day, sec // 3600, (sec // 60) % 60, sec % 60)


def github_issues():
    labels_pool = [
        {"id": 208045946, "node_id": "MDU6TGFiZWwyMDgwNDU5NDY=", "url": "https://api.github.com/repos/o/r/labels/bug",
         "name": "bug", "color": "d73a4a", "default": True, "description": "Something isn't working"},
        {"id": 208045947, "node_id": "MDU6TGFiZWwyMDgwNDU5NDc=", "url": "https://api.github.com/repos/o/r/labels/enhancement",
         "name": "enhancement", "color": "a2eeef", "default": True, "description": None},
        {"id": 208045948, "node_id": "MDU6TGFiZWwyMDgwNDU5NDg=", "url": "https://api.github.com/repos/o/r/labels/i18n",
         "name": "i18n / 国际化", "color": "0e8a16", "default": False, "description": "翻译与本地化"},
    ]
    bodies = [
        "Steps to reproduce:\n1. call `GET /v1/orders?limit=100`\n2. response has \"items\": []\n3. retry 3×\n\n"
        "Expected: 200 with data. Actual: 500 after ~30s.\n\n```json\n{\"error\":\"timeout\",\"trace\":\"%s\"}\n```\n" % hx(16),
        "这个接口在 **iOS 17.2** 上偶发失败，错误码 `E_CONN_RESET`。\n复现率约 3%，日志见附件。",
        "Emoji 也要能过：🚀 ✅ 👨‍👩‍👧‍👦 \u200b zero-width space 前面有一个。\nTab\there, quote \" here, backslash \\ here.",
    ]
    out = []
    for i in range(40):
        n = i + 1
        issue = {
            "url": "https://api.github.com/repos/acme/platform/issues/%d" % n,
            "repository_url": "https://api.github.com/repos/acme/platform",
            "labels_url": "https://api.github.com/repos/acme/platform/issues/%d/labels{/name}" % n,
            "comments_url": "https://api.github.com/repos/acme/platform/issues/%d/comments" % n,
            "events_url": "https://api.github.com/repos/acme/platform/issues/%d/events" % n,
            "html_url": "https://github.com/acme/platform/issues/%d" % n,
            "id": 400000000 + n * 7919,
            "node_id": "I_kwDO" + hx(12),
            "number": n,
            "title": rnd.choice([
                "Timeout when listing orders with limit>100 (%d)" % n,
                "内存泄漏：长连接 30 分钟后 RSS 涨到 2GB",
                "feat: 支持 RFC 7396 merge patch 的批量应用",
                "Regression in v2.3.%d: unicode keys break lookup" % (n % 9),
            ]),
            "user": {
                "login": rnd.choice(["greatdiviner", "octocat", "dependabot[bot]", "renovate[bot]", "李雷"]),
                "id": 1000000 + n,
                "node_id": "MDQ6VXNlcj" + hx(8),
                "avatar_url": "https://avatars.githubusercontent.com/u/%d?v=4" % (1000000 + n),
                "gravatar_id": "",
                "url": "https://api.github.com/users/u%d" % n,
                "html_url": "https://github.com/u%d" % n,
                "followers_url": "https://api.github.com/users/u%d/followers" % n,
                "type": "Bot" if n % 7 == 0 else "User",
                "site_admin": False,
            },
            "labels": rnd.sample(labels_pool, rnd.randint(0, 3)),
            "state": "open" if n % 5 else "closed",
            "locked": n % 11 == 0,
            "assignee": None if n % 3 else {
                "login": "maintainer", "id": 424242, "type": "User", "site_admin": True,
            },
            "assignees": [] if n % 4 else [{"login": "maintainer", "id": 424242, "type": "User", "site_admin": True}],
            "milestone": None if n % 2 else {
                "url": "https://api.github.com/repos/acme/platform/milestones/1",
                "html_url": "https://github.com/acme/platform/milestone/1",
                "labels_url": "https://api.github.com/repos/acme/platform/milestones/1/labels",
                "id": 1002604, "node_id": "MDk6TWlsZXN0b25lMTAwMjYwNA==", "number": 1,
                "title": "v2.4 稳定版", "description": "Blocking for GA", "creator": {"login": "greatdiviner", "id": 1},
                "open_issues": 12, "closed_issues": 34, "state": "open",
                "created_at": iso(1, 3600), "updated_at": iso(20, 7200),
                "due_on": "2027-01-15T00:00:00Z", "closed_at": None,
            },
            "comments": rnd.randint(0, 30),
            "created_at": iso(rnd.randint(1, 28), rnd.randint(0, 86399)),
            "updated_at": iso(rnd.randint(1, 28), rnd.randint(0, 86399)),
            "closed_at": None if n % 5 else iso(28, 43200),
            "author_association": rnd.choice(["OWNER", "MEMBER", "CONTRIBUTOR", "NONE"]),
            "active_lock_reason": None if n % 11 else "resolved",
            "body": bodies[i % len(bodies)],
            "reactions": {
                "url": "https://api.github.com/repos/acme/platform/issues/%d/reactions" % n,
                "total_count": rnd.randint(0, 99), "+1": rnd.randint(0, 50), "-1": 0,
                "laugh": rnd.randint(0, 9), "hooray": 0, "confused": rnd.randint(0, 5),
                "heart": rnd.randint(0, 20), "rocket": 0, "eyes": rnd.randint(0, 40),
            },
            "timeline_url": "https://api.github.com/repos/acme/platform/issues/%d/timeline" % n,
            "performed_via_github_app": None,
            "state_reason": None if n % 5 else "completed",
        }
        if n % 9 == 0:
            issue["pull_request"] = {
                "url": "https://api.github.com/repos/acme/platform/pulls/%d" % n,
                "html_url": "https://github.com/acme/platform/pull/%d" % n,
                "diff_url": "https://github.com/acme/platform/pull/%d.diff" % n,
                "patch_url": "https://github.com/acme/platform/pull/%d.patch" % n,
                "merged_at": None,
            }
        if n % 13 == 0:
            issue["draft"] = False
            issue["extra_field_added_by_a_future_api_version"] = {"nested": [1, 2, 3], "ok": True}
        out.append(issue)
    return out


def stripe_event():
    return {
        "id": "evt_1Qk" + hx(20),
        "object": "event",
        "api_version": "2024-06-20",
        "created": 1798761600,
        "data": {
            "object": {
                "id": "ch_3Qk" + hx(18),
                "object": "charge",
                "amount": 199900,
                "amount_captured": 199900,
                "amount_refunded": 0,
                "application": None,
                "application_fee_amount": None,
                "balance_transaction": "txn_3Qk" + hx(16),
                "billing_details": {
                    "address": {
                        "city": "西安", "country": "CN",
                        "line1": "雁塔区高新路 25 号 A 座 1801", "line2": "靠近地铁 3 号线科技路站",
                        "postal_code": "710065", "state": "陕西",
                    },
                    "email": "buyer+orders@example.com",
                    "name": "李 雷",
                    "phone": "+86 138 0000 0000",
                },
                "calculated_statement_descriptor": "ACME*ORDER",
                "captured": True,
                "created": 1798761599,
                "currency": "cny",
                "customer": "cus_Qk" + hx(14),
                "description": "订单 #20270102-000123 · 2 件商品",
                "destination": None,
                "disputed": False,
                "failure_balance_transaction": None,
                "failure_code": None,
                "failure_message": None,
                "fraud_details": {},
                "invoice": None,
                "livemode": True,
                "metadata": {
                    "order_id": "20270102000123",
                    "sku_count": "2",
                    "campaign": "winter_sale_2027",
                    "note": "客户要求周末送达；备注含 \"引号\" 与换行\n第二行",
                },
                "outcome": {
                    "network_status": "approved_by_network",
                    "reason": None,
                    "risk_level": "normal",
                    "risk_score": 12,
                    "seller_message": "Payment complete.",
                    "type": "authorized",
                },
                "paid": True,
                "payment_method": "pm_1Qk" + hx(16),
                "payment_method_details": {
                    "card": {
                        "amount_authorized": 199900, "brand": "unionpay", "checks": {
                            "address_line1_check": "pass", "address_postal_code_check": "pass",
                            "cvc_check": "pass",
                        },
                        "country": "CN", "exp_month": 11, "exp_year": 2030, "fingerprint": hx(16),
                        "funding": "credit", "installments": None, "last4": "4242",
                        "mandate": None, "network": "unionpay", "three_d_secure": {
                            "authentication_flow": None, "result": "authenticated",
                            "result_reason": None, "version": "2.2.0",
                        },
                        "wallet": None,
                    },
                    "type": "card",
                },
                "receipt_email": "buyer+orders@example.com",
                "receipt_number": None,
                "receipt_url": "https://pay.example.com/receipts/rcpt_" + hx(12),
                "refunded": False,
                "refunds": {
                    "object": "list", "data": [], "has_more": False,
                    "total_count": 0, "url": "/v1/charges/ch_3Qk" + hx(18) + "/refunds",
                },
                "review": None,
                "shipping": None,
                "source": None,
                "source_transfer": None,
                "statement_descriptor": None,
                "statement_descriptor_suffix": None,
                "status": "succeeded",
                "transfer_data": None,
                "transfer_group": "ORDER_20270102000123",
            },
            "previous_attributes": None,
        },
        "livemode": True,
        "pending_webhooks": 2,
        "request": {"id": "req_" + hx(14), "idempotency_key": "8f14e45f-ceea-467f-a8b0-" + hx(12)},
        "type": "charge.succeeded",
    }


def k8s_pod():
    containers = []
    for i, name in enumerate(["api", "sidecar-envoy", "log-shipper"]):
        containers.append({
            "name": name,
            "image": "registry.example.com/acme/%s:v2.4.%d@sha256:%s" % (name, i, hx(64)),
            "command": ["/usr/local/bin/%s" % name, "--config=/etc/%s/config.yaml" % name],
            "args": ["--log-level=info", "--metrics-addr=:9090", "--enable-pprof"],
            "ports": [{"name": "http", "containerPort": 8080 + i, "protocol": "TCP"}],
            "env": [
                {"name": "POD_NAME", "valueFrom": {"fieldRef": {"apiVersion": "v1", "fieldPath": "metadata.name"}}},
                {"name": "NODE_NAME", "valueFrom": {"fieldRef": {"fieldPath": "spec.nodeName"}}},
                {"name": "JAVA_TOOL_OPTIONS", "value": "-Xms512m -Xmx2g -XX:+UseG1GC -Dfile.encoding=UTF-8"},
                {"name": "TZ", "value": "Asia/Shanghai"},
            ],
            "resources": {
                "limits": {"cpu": "2", "memory": "2Gi", "ephemeral-storage": "4Gi"},
                "requests": {"cpu": "500m", "memory": "512Mi", "ephemeral-storage": "1Gi"},
            },
            "volumeMounts": [{"name": "config", "mountPath": "/etc/%s" % name, "readOnly": True}],
            "livenessProbe": {
                "httpGet": {"path": "/healthz", "port": 8080 + i, "scheme": "HTTP"},
                "initialDelaySeconds": 10, "periodSeconds": 10, "timeoutSeconds": 1, "failureThreshold": 3,
            },
            "readinessProbe": {
                "exec": {"command": ["sh", "-c", "curl -fsS localhost:%d/ready || exit 1" % (8080 + i)]},
                "periodSeconds": 5, "successThreshold": 1, "failureThreshold": 2,
            },
            "terminationMessagePath": "/dev/termination-log",
            "terminationMessagePolicy": "File",
            "imagePullPolicy": "IfNotPresent",
            "securityContext": {"runAsNonRoot": True, "runAsUser": 1000, "allowPrivilegeEscalation": False},
        })
    return {
        "apiVersion": "v1",
        "kind": "Pod",
        "metadata": {
            "name": "api-7d9f8c6b5d-x2vql",
            "generateName": "api-7d9f8c6b5d-",
            "namespace": "prod-cn-north",
            "uid": "0f8b6c1e-2d34-4a5b-9c7d-" + hx(12),
            "resourceVersion": "184467440",
            "creationTimestamp": "2027-01-02T03:04:05Z",
            "labels": {
                "app.kubernetes.io/name": "api", "app.kubernetes.io/instance": "api-prod",
                "app.kubernetes.io/version": "2.4.7", "app.kubernetes.io/component": "backend",
                "app.kubernetes.io/part-of": "acme-platform", "app.kubernetes.io/managed-by": "Helm",
                "pod-template-hash": "7d9f8c6b5d", "topology.kubernetes.io/zone": "cn-north-1a",
            },
            "annotations": {
                "kubectl.kubernetes.io/restartedAt": "2027-01-02T03:04:05Z",
                "prometheus.io/scrape": "true", "prometheus.io/port": "9090", "prometheus.io/path": "/metrics",
                "checksum/config": hx(64),
                "description": "本 Pod 由 Deployment api 滚动更新产生；注解里可能含中文、引号 \" 与换行\n",
            },
            "ownerReferences": [{
                "apiVersion": "apps/v1", "kind": "ReplicaSet", "name": "api-7d9f8c6b5d",
                "uid": "9a8b7c6d-5e4f-3a2b-1c0d-" + hx(12), "controller": True, "blockOwnerDeletion": True,
            }],
        },
        "spec": {
            "volumes": [
                {"name": "config", "configMap": {"name": "api-config", "defaultMode": 420, "optional": False}},
                {"name": "kube-api-access-xxxxx", "projected": {"defaultMode": 420, "sources": [
                    {"serviceAccountToken": {"expirationSeconds": 3607, "path": "token"}},
                    {"configMap": {"name": "kube-root-ca.crt", "items": [{"key": "ca.crt", "path": "ca.crt"}]}},
                    {"downwardAPI": {"items": [{"path": "namespace", "fieldRef": {"fieldPath": "metadata.namespace"}}]}},
                ]}},
            ],
            "initContainers": [{
                "name": "wait-for-db", "image": "busybox:1.36",
                "command": ["sh", "-c", "until nc -z postgres 5432; do echo waiting; sleep 2; done"],
                "resources": {}, "terminationMessagePolicy": "File", "imagePullPolicy": "IfNotPresent",
            }],
            "containers": containers,
            "restartPolicy": "Always",
            "terminationGracePeriodSeconds": 45,
            "dnsPolicy": "ClusterFirst",
            "serviceAccountName": "api",
            "serviceAccount": "api",
            "nodeName": "cn-north-1a-node-0042",
            "securityContext": {"seccompProfile": {"type": "RuntimeDefault"}},
            "schedulerName": "default-scheduler",
            "tolerations": [
                {"key": "node.kubernetes.io/not-ready", "operator": "Exists", "effect": "NoExecute", "tolerationSeconds": 300},
                {"key": "dedicated", "operator": "Equal", "value": "backend", "effect": "NoSchedule"},
            ],
            "priorityClassName": "high-priority",
            "enableServiceLinks": True,
            "preemptionPolicy": "PreemptLowerPriority",
        },
        "status": {
            "phase": "Running",
            "conditions": [
                {"type": "Initialized", "status": "True", "lastProbeTime": None, "lastTransitionTime": "2027-01-02T03:04:10Z"},
                {"type": "Ready", "status": "True", "lastProbeTime": None, "lastTransitionTime": "2027-01-02T03:04:30Z"},
                {"type": "ContainersReady", "status": "True", "lastProbeTime": None, "lastTransitionTime": "2027-01-02T03:04:30Z"},
                {"type": "PodScheduled", "status": "True", "lastProbeTime": None, "lastTransitionTime": "2027-01-02T03:04:05Z"},
            ],
            "hostIP": "10.12.34.56", "hostIPs": [{"ip": "10.12.34.56"}, {"ip": "fd00::1234"}],
            "podIP": "10.244.7.19", "podIPs": [{"ip": "10.244.7.19"}],
            "startTime": "2027-01-02T03:04:05Z",
            "containerStatuses": [
                {
                    "name": c["name"], "image": c["image"], "imageID": "sha256:" + hx(64),
                    "containerID": "containerd://" + hx(64), "ready": True, "started": True,
                    "restartCount": 0, "lastState": {},
                    "state": {"running": {"startedAt": "2027-01-02T03:04:12Z"}},
                } for c in containers
            ],
            "qosClass": "Burstable",
        },
    }


def openapi_fragment():
    return {
        "openapi": "3.1.0",
        "info": {"title": "Acme Orders API", "version": "2.4.7", "summary": "订单读写",
                 "description": "所有金额以分为单位；时间戳为 RFC 3339。\n错误码见 `components.schemas.Error`。"},
        "servers": [{"url": "https://api.example.com/v1", "description": "生产"},
                    {"url": "https://api.staging.example.com/v1", "description": "预发"}],
        "paths": {
            "/orders": {
                "get": {
                    "operationId": "listOrders", "summary": "分页列出订单",
                    "parameters": [
                        {"name": "limit", "in": "query", "required": False,
                         "schema": {"type": "integer", "minimum": 1, "maximum": 100, "default": 20}},
                        {"name": "cursor", "in": "query", "schema": {"type": "string", "nullable": True}},
                        {"name": "status", "in": "query",
                         "schema": {"type": "string", "enum": ["pending", "paid", "shipped", "closed", "refunded"]}},
                        {"name": "X-Request-Id", "in": "header", "schema": {"type": "string", "format": "uuid"}},
                    ],
                    "responses": {
                        "200": {"description": "订单列表", "content": {"application/json": {
                            "schema": {"$ref": "#/components/schemas/OrderPage"}}}},
                        "400": {"description": "参数错误", "content": {"application/json": {
                            "schema": {"$ref": "#/components/schemas/Error"}}}},
                        "429": {"description": "限流；`Retry-After` 为秒数",
                                "headers": {"Retry-After": {"schema": {"type": "integer"}}}},
                    },
                },
                "post": {
                    "operationId": "createOrder", "summary": "创建订单",
                    "requestBody": {"required": True, "content": {"application/json": {
                        "schema": {"$ref": "#/components/schemas/OrderCreate"},
                        "examples": {"minimal": {"value": {"items": [{"sku": "SKU-001", "qty": 1}]}}},
                    }}},
                    "responses": {"201": {"description": "已创建"}},
                },
            },
            "/orders/{order_id}/refunds": {
                "post": {
                    "operationId": "refundOrder",
                    "parameters": [{"name": "order_id", "in": "path", "required": True,
                                    "schema": {"type": "string", "pattern": "^[0-9]{14,20}$"}}],
                    "requestBody": {"content": {"application/json": {"schema": {
                        "type": "object", "required": ["amount_cents"],
                        "properties": {
                            "amount_cents": {"type": "integer", "minimum": 1},
                            "reason": {"type": "string", "enum": ["duplicate", "fraudulent", "requested_by_customer"]},
                            "metadata": {"type": "object", "additionalProperties": {"type": "string"}},
                        }}}}},
                    "responses": {"200": {"description": "退款已受理"}},
                }
            },
        },
        "components": {
            "schemas": {
                "OrderPage": {
                    "type": "object", "required": ["items", "next_cursor"],
                    "properties": {
                        "items": {"type": "array", "items": {"$ref": "#/components/schemas/Order"}},
                        "next_cursor": {"type": ["string", "null"]},
                        "total": {"type": "integer", "format": "int64"},
                    },
                },
                "Order": {
                    "type": "object",
                    "required": ["id", "status", "amount_cents", "created_at", "items"],
                    "properties": {
                        "id": {"type": "string", "example": "20270102000123"},
                        "status": {"type": "string", "enum": ["pending", "paid", "shipped", "closed", "refunded"]},
                        "amount_cents": {"type": "integer", "format": "int64", "example": 199900},
                        "currency": {"type": "string", "default": "CNY"},
                        "created_at": {"type": "string", "format": "date-time"},
                        "items": {"type": "array", "items": {"$ref": "#/components/schemas/OrderItem"}},
                        "shipping": {"oneOf": [{"$ref": "#/components/schemas/Address"}, {"type": "null"}]},
                        "metadata": {"type": "object", "additionalProperties": True},
                    },
                },
                "OrderItem": {
                    "type": "object", "required": ["sku", "qty"],
                    "properties": {
                        "sku": {"type": "string", "pattern": "^SKU-[0-9]{3,6}$"},
                        "qty": {"type": "integer", "minimum": 1, "maximum": 999},
                        "unit_price_cents": {"type": "integer"},
                        "title": {"type": "string", "maxLength": 200},
                        "attributes": {"type": "object", "properties": {
                            "color": {"type": "string"}, "size": {"type": "string"}}},
                    },
                },
                "Address": {
                    "type": "object", "required": ["country"],
                    "properties": {
                        "country": {"type": "string", "pattern": "^[A-Z]{2}$"},
                        "province": {"type": "string"}, "city": {"type": "string"},
                        "line1": {"type": "string"}, "line2": {"type": ["string", "null"]},
                        "postal_code": {"type": "string"}, "phone": {"type": ["string", "null"]},
                    },
                    "example": {"country": "CN", "province": "陕西", "city": "西安",
                                "line1": "高新路 25 号", "line2": None,
                                "postal_code": "710065", "phone": "+86 138 0000 0000"},
                },
                "OrderCreate": {
                    "allOf": [
                        {"$ref": "#/components/schemas/Order"},
                        {"type": "object", "required": ["idempotency_key"],
                         "properties": {"idempotency_key": {"type": "string", "format": "uuid"}}},
                    ]
                },
                "Error": {
                    "type": "object", "required": ["code", "message"],
                    "properties": {
                        "code": {"type": "string", "enum": ["bad_request", "not_found", "rate_limited", "internal"]},
                        "message": {"type": "string"},
                        "details": {"type": "array", "items": {"type": "object"}},
                        "trace_id": {"type": "string"},
                    },
                },
            }
        },
        "x-internal-owner": "team-orders@example.com",
    }


def npm_lock():
    pkgs = {}
    names = ["lodash", "@types/node", "typescript", "eslint", "@eslint/js", "vitest", "zod",
             "date-fns", "@tanstack/react-query", "react", "react-dom", "undici"]
    for name in names:
        v = rnd.choice(["4.17.21", "20.11.30", "5.4.5", "9.4.0", "4.12.1"])
        entry = {
            "version": v,
            "resolved": "https://registry.npmjs.org/%s/-/%s-%s.tgz" % (name.replace("/", "%2f"), name.split("/")[-1], v),
            "integrity": "sha512-" + hx(64) + "==",
        }
        if name in ("typescript", "eslint", "vitest"):
            entry["dev"] = True
        if name in ("react", "react-dom"):
            entry["peer"] = True
        if name == "zod":
            entry["license"] = "MIT"
        if name == "undici":
            entry["engines"] = {"node": ">=18.17"}
            entry["optional"] = True
        deps = {}
        for d in rnd.sample(names, rnd.randint(0, 3)):
            if d != name:
                deps[d] = rnd.choice(["^1.2.3", ">=20", "~5.4.0", "*"])
        if deps:
            entry["dependencies"] = deps
        pkgs["node_modules/%s" % name] = entry
    pkgs["node_modules/@eslint/js/node_modules/levn"] = {
        "version": "0.4.1",
        "resolved": "https://registry.npmjs.org/levn/-/levn-0.4.1.tgz",
        "integrity": "sha512-" + hx(64) + "==",
        "dependencies": {"prelude-ls": "^1.2.1", "type-check": "~0.4.0"},
    }
    return {
        "name": "acme-platform-web",
        "version": "2.4.7",
        "lockfileVersion": 3,
        "requires": True,
        "packages": pkgs,
    }


def prometheus():
    results = []
    for i in range(24):
        results.append({
            "metric": {
                "__name__": "http_request_duration_seconds_bucket",
                "instance": "10.244.7.%d:9090" % (19 + i),
                "job": "api-prod", "le": rnd.choice(["0.005", "0.01", "0.025", "0.05", "0.1", "0.25", "0.5", "+Inf"]),
                "method": rnd.choice(["GET", "POST", "PUT", "DELETE"]),
                "path": rnd.choice(["/orders", "/orders/:id", "/healthz"]),
                "pod": "api-7d9f8c6b5d-%s" % hx(5),
                "status_class": rnd.choice(["2xx", "4xx", "5xx"]),
            },
            "values": [[1798761600.0 + 15 * k, "%d" % rnd.randint(0, 5000)] for k in range(8)],
        })
    return {
        "status": "success",
        "data": {
            "resultType": "matrix",
            "result": results,
        },
        "warnings": ["8 results truncated due to limits"],
    }


def elasticsearch():
    hits = []
    for i in range(20):
        hits.append({
            "_index": "orders-2027.01.02",
            "_type": "_doc",
            "_id": "20270102000123-%02d" % i,
            "_score": round(rnd.uniform(0.5, 9.9), 7),
            "_source": {
                "@timestamp": iso(rnd.randint(1, 2), rnd.randint(0, 86399)),
                "order_id": "2027010200%04d" % i,
                "status": rnd.choice(["paid", "shipped", "refunded"]),
                "amount_cents": rnd.randint(100, 900000),
                "customer": {"id": "cus_%s" % hx(8), "tags": ["vip", "repeat"], "ltv_cents": rnd.randint(0, 10 ** 7)},
                "items": [{"sku": "SKU-%03d" % rnd.randint(1, 999), "qty": rnd.randint(1, 5),
                           "title": rnd.choice(["机械键盘 · 87 键", "USB-C 扩展坞", "降噪耳机"])}],
                "geo": {"lat": round(rnd.uniform(30, 45), 6), "lon": round(rnd.uniform(100, 125), 6)},
                "message": "支付成功，含 \"引号\"、\\反斜杠、\n换行与 emoji 🎉",
            },
            "sort": [1798761600000, i],
        })
    return {
        "took": 17,
        "timed_out": False,
        "_shards": {"total": 5, "successful": 5, "skipped": 0, "failed": 0},
        "hits": {
            "total": {"value": 10000, "relation": "gte"},
            "max_score": 9.9,
            "hits": hits,
        },
        "aggregations": {
            "by_status": {"doc_count_error_upper_bound": 0, "sum_other_doc_count": 0,
                          "buckets": [{"key": s, "doc_count": rnd.randint(100, 5000)} for s in
                                      ["paid", "shipped", "refunded", "closed"]]},
            "amount_stats": {"count": 10000, "min": 100.0, "max": 899999.0,
                             "avg": 45123.4567, "sum": 451234567.0,
                             "sum_of_squares": 1.23456789e14, "variance": 1.0e10, "std_deviation": 98765.4321},
        },
    }


def jwks():
    return {
        "issuer": "https://auth.example.com",
        "authorization_endpoint": "https://auth.example.com/oauth2/authorize",
        "token_endpoint": "https://auth.example.com/oauth2/token",
        "jwks_uri": "https://auth.example.com/.well-known/jwks.json",
        "userinfo_endpoint": "https://auth.example.com/oauth2/userinfo",
        "scopes_supported": ["openid", "profile", "email", "offline_access", "orders:read", "orders:write"],
        "response_types_supported": ["code", "code id_token", "token id_token"],
        "claims_supported": ["sub", "iss", "aud", "exp", "iat", "name", "preferred_username", "locale"],
        "ui_locales_supported": ["zh-CN", "zh-Hant", "en-US", "ja-JP"],
        "service_documentation": "https://docs.example.com/auth",
        "display_name#zh-CN": "示例认证中心（生产）",
        "keys": [
            {
                "kty": "RSA", "use": "sig", "alg": "RS256", "kid": "2027-01-" + hx(8),
                "n": "".join(rnd.choice("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_")
                             for _ in range(342)),
                "e": "AQAB", "x5c": ["MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8A" + hx(64)],
                "x5t": "".join(rnd.choice("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")
                              for _ in range(27)),
                "x5t#S256": "".join(rnd.choice("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")
                                   for _ in range(43)),
            },
            {
                "kty": "EC", "crv": "P-256", "use": "sig", "alg": "ES256", "kid": "ec-" + hx(10),
                "x": "".join(rnd.choice("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_")
                             for _ in range(43)),
                "y": "".join(rnd.choice("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_")
                             for _ in range(43)),
            },
            {"kty": "oct", "use": "sig", "alg": "HS256", "kid": "hmac-1", "k": "c2VjcmV0LWtleS1mb3ItdGVzdHM"},
        ],
    }


def s3_list():
    contents = []
    for i in range(30):
        size = rnd.choice([0, 1, 1024, 1048576, 999999999, 4294967296, 1234567890123])
        contents.append({
            "Key": "backups/2027/01/02/orders-%05d.json.gz" % i,
            "LastModified": iso(rnd.randint(1, 2), rnd.randint(0, 86399)),
            "ETag": "\"%s\"" % hx(32),
            "ChecksumAlgorithm": ["CRC32", "CRC32C", "SHA1", "SHA256"],
            "Size": size,
            "StorageClass": rnd.choice(["STANDARD", "STANDARD_IA", "GLACIER", "ONEZONE_IA"]),
            "Owner": {"DisplayName": "acme-data", "ID": hx(64)},
            "RestoreStatus": {"IsRestoreInProgress": False, "RestoreExpiryDate": None},
        })
    return {
        "Name": "acme-prod-backups",
        "Prefix": "backups/2027/01/02/",
        "KeyCount": len(contents),
        "MaxKeys": 1000,
        "Delimiter": "/",
        "IsTruncated": True,
        "NextContinuationToken": "1" + hx(200) + "==",
        "Contents": contents,
        "CommonPrefixes": [{"Prefix": "backups/2027/01/02/sub-%02d/" % i} for i in range(5)],
        "EncodingType": "url",
    }


def order_webhook():
    items = []
    for i in range(3):
        items.append({
            "sku": "SKU-%03d" % (100 + i),
            "title": ["静音机械键盘 87 键", "USB-C 11 合 1 扩展坞", "主动降噪耳机 Pro"][i],
            "qty": rnd.randint(1, 3),
            "unit_price_cents": [49900, 29900, 129900][i],
            "discount_cents": [5000, 0, 20000][i],
            "attributes": {"color": ["白", "灰", "黑"][i], "size": "standard"},
            "image": "https://cdn.example.com/p/%d/%s.webp" % (100 + i, hx(16)),
        })
    subtotal = sum(x["unit_price_cents"] * x["qty"] for x in items) - sum(x["discount_cents"] for x in items)
    return {
        "event_id": "evt_" + hx(24),
        "event_type": "order.paid",
        "occurred_at": "2027-01-02T11:22:33.456+08:00",
        "order": {
            "id": "20270102000123",
            "snowflake_id": 1234567890123456789,
            "status": "paid",
            "currency": "CNY",
            "amounts": {
                "subtotal_cents": subtotal, "shipping_cents": 0, "tax_cents": 0,
                "discount_cents": 25000, "total_cents": subtotal, "refunded_cents": 0,
                "exchange_rate": 1.0,
            },
            "items": items,
            "shipping": {
                "receiver": "李雷", "phone": "13800000000",
                "address": "陕西省西安市雁塔区高新路 25 号 A 座 1801 室",
                "postal_code": "710065", "province": "陕西", "city": "西安", "district": "雁塔",
                "carrier": "SF", "tracking_no": None, "promise_delivery_at": "2027-01-04T20:00:00+08:00",
            },
            "payment": {
                "method": "card", "brand": "unionpay", "last4": "4242",
                "transaction_id": "txn_" + hx(20), "paid_at": "2027-01-02T11:22:31.012+08:00",
                "installments": 0, "risk_score": 12, "three_ds": True,
            },
            "buyer": {"user_id": 987654321, "nickname": "匿名用户_8f2c", "member_level": 3, "vip": True},
            "metadata": {"channel": "miniapp", "campaign": "winter_sale_2027", "ab_bucket": "B",
                         "extra": {"note": None, "flags": ["new_checkout", "coupon_stack"]}},
        },
        "signature": hx(64),
        "attempt": 1,
    }


def log_batch():
    logs = []
    paths = ["/v1/orders", "/v1/orders/20270102000123", "/v1/healthz", "/v1/auth/token"]
    for i in range(60):
        logs.append({
            "ts": round(1798761600.0 + i * 0.017, 6),
            "level": rnd.choice(["info", "info", "info", "warn", "error", "debug"]),
            "logger": "com.acme.order.HttpHandler",
            "msg": rnd.choice([
                "request completed in %.3f ms" % rnd.uniform(0.5, 250),
                "cache miss, falling back to DB",
                "upstream said: \"service unavailable\" (retry 1/3)",
                "订单状态更新：paid → shipped",
                "line1\nline2\twith tab and \\ backslash and unicode ✓",
            ]),
            "trace_id": hx(32),
            "span_id": hx(16),
            "duration_ms": round(rnd.uniform(0.1, 900), 3),
            "http": {
                "method": rnd.choice(["GET", "POST"]),
                "path": rnd.choice(paths),
                "status": rnd.choice([200, 200, 201, 304, 400, 404, 429, 500, 503]),
                "bytes": rnd.randint(0, 65536),
                "headers": {
                    "user-agent": "acme-ios/2.4.7 (iPhone15,3; iOS 17.2)",
                    "x-request-id": hx(32),
                    "accept-encoding": "gzip, deflate, br",
                    "content-type": "application/json; charset=utf-8",
                },
            },
            "user": None if i % 9 else {"id": 987654321, "roles": ["buyer"], "ip": "10.244.7.%d" % (i % 250)},
            "stack": None if i % 17 else "java.lang.IllegalStateException: boom\n\tat com.acme.Order.<init>(Order.java:42)",
        })
    return {"count": len(logs), "truncated": False, "logs": logs}


def config_deep():
    leaf = {
        "name": "leaf", "enabled": True, "ratio": 1e-7, "big": 6.02e23, "neg_zero": -0.0,
        "i53": 9007199254740991, "i53p1": 9007199254740993, "i64max": 9223372036854775807,
        "u64max": 18446744073709551615, "tiny": 5e-324, "huge": 1.7976931348623157e308,
        "empty_obj": {}, "empty_arr": [], "null": None,
        "strings": ["", " ", "  \t\n", "中文", "emoji 🚀", "\u0000not allowed in JSON but \\u0000 is"],
        "mixed": [1, 1.5, True, None, "s", [], {}],
    }
    node = leaf
    for i in range(12):
        node = {"level%d" % i: node, "siblings": [{"k": i}, {"k": i + 1}], "note": "depth %d 层" % i}
    node["tail"] = [[[[["deep array"]]]]]
    return {
        "service": "acme-platform",
        "version": "2.4.7",
        "config": node,
        "features": {k: rnd.choice([True, False]) for k in
                     ["new_checkout", "coupon_stack", "async_refund", "dark_mode", "cn_payments"]},
        "limits": {"qps": 5000, "burst": 10000, "body_bytes": 1048576, "timeout_ms": 2500.5},
    }


def big_string():
    chunk = ("The quick brown fox jumps over the lazy dog. 敏捷的棕色狐狸跳过懒狗。"
             "0123456789abcdefghijklmnopqrstuvwxyz ")
    body = (chunk * (96 * 1024 // len(chunk) + 1))[:96 * 1024]
    body = body[:-8] + " quote:\" end"
    return {"id": "big-1", "encoding": "utf-8", "bytes": len(body.encode("utf-8")), "body": body}


FILES = [
    ("github_issues.json", github_issues, None),
    ("stripe_event.json", stripe_event, None),
    ("k8s_pod.json", k8s_pod, None),
    ("openapi_fragment.json", openapi_fragment, None),
    ("npm_lock.json", npm_lock, None),
    ("prometheus.json", prometheus, None),
    ("elasticsearch.json", elasticsearch, None),
    ("jwks.json", jwks, None),
    ("s3_list.json", s3_list, None),
    ("order_webhook.json", order_webhook, None),
    ("log_batch.json", log_batch, None),
    ("config_deep.json", config_deep, None),
    ("pretty.json", config_deep, 4),
    ("big_string.json", big_string, None),
]


def main():
    if "--list" in sys.argv:
        for name, _, _ in FILES:
            print(name)
        return
    os.makedirs(OUT, exist_ok=True)
    total = 0
    for name, fn, indent in FILES:
        obj = fn()
        p = os.path.join(OUT, name)
        with open(p, "w", encoding="utf-8") as f:
            json.dump(obj, f, ensure_ascii=False, indent=indent,
                      separators=None if indent else (",", ":"))
        n = os.path.getsize(p)
        total += n
        print("  %-22s %8d B" % (name, n))
    print("  %-22s %8d B" % ("合计", total))


if __name__ == "__main__":
    main()
