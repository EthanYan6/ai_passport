// main/zcode_ca.h —— 智谱系站点（open.bigmodel.cn / zcode.z.ai）证书链锚点
//（公开 CA 证书，非密钥）
//
// 两个站点的服务器证书链：*.bigmodel.cn / *.z.ai
//   <- WoTrus RSA DV SSL CA 2（本锚点，RSA-3072）
//   <- Sectigo Public Server Authentication Root R46（RSA-4096）
//   <- USERTrust RSA Certification Authority（RSA-4096）
// 锚定中间 CA（WoTrus，3072 位）而非根：ESP32-C3 的 RSA 硬件加速器上限
// 3072 位、软件大数运算在设备小内存堆上对 4096 位模幂会间歇性失败，
// 链上两级 4096 位验签走不通；锚定 WoTrus 后只需一次 leaf 的 3072 位
// 验签，整条链自洽（leaf 的 issuer 即本锚点）。中间 CA pinning 是公开
// 证书的标准做法。
// WoTrus RSA DV SSL CA 2 SHA-256：
// DB:10:CA:90:08:7D:E9:AA:76:AF:BA:F8:45:3B:F4:EF:39:D7:15:
// 6D:4D:D8:AD:43:6D:F8:DC:6E:BD:5C:A9:AF
#pragma once

static const char ZCODE_CA_PEM[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIGJTCCBA2gAwIBAgIRAIKE8boprTNNii0M6mX4QDYwDQYJKoZIhvcNAQEMBQAw\n"
    "XzELMAkGA1UEBhMCR0IxGDAWBgNVBAoTD1NlY3RpZ28gTGltaXRlZDE2MDQGA1UE\n"
    "AxMtU2VjdGlnbyBQdWJsaWMgU2VydmVyIEF1dGhlbnRpY2F0aW9uIFJvb3QgUjQ2\n"
    "MB4XDTI1MDgyMDAwMDAwMFoXDTM1MDgxOTIzNTk1OVowSjELMAkGA1UEBhMCQ04x\n"
    "GjAYBgNVBAoTEVdvVHJ1cyBDQSBMaW1pdGVkMR8wHQYDVQQDExZXb1RydXMgUlNB\n"
    "IERWIFNTTCBDQSAyMIIBojANBgkqhkiG9w0BAQEFAAOCAY8AMIIBigKCAYEA4tLx\n"
    "xDhsoE+TAj7tJnUF6fPhBujwDYrMQeP5W3M+i0MI8jjzqYv90WS5rgOpZ+EwwBmz\n"
    "jVUNeAeUQcWyTpNUd9yAqmWmjixFxqCLo4SD3PF4Y5mh1UAzfIomQ0XG7X+XOjQz\n"
    "nzHmoSg8p17IpF681Qhdc+jCGudqnr/kzwNxb2JxMRV3DN8W+eEZGzFVwW86cTG5\n"
    "qRf8GKcaOj19c6B3+pY6kcXLM7OUUfLEiS4FS6UUhjq131+x+8ngx5KI0fN/KC7B\n"
    "OmLmF1BnGZX5ci92MERAQQtzwgM0dZLt51ZWA39zQlAUpkAryv1/8I9xImxDWcU3\n"
    "eIEfQ209igDqRQhiVP4TAfZll+Q9m+xlyqOPjCpvFOsOBNtPvkWnE8nNoauYj6+m\n"
    "lkLMT166j4YX6r26BBLmpM4B3S8KNUeNr/tswwpBlfNlIk8dQcF6ZaSNpUC6qdI1\n"
    "qyUxEs7U3Fo04/aLHlcRujvJ+xS35hGYvxU565O04isdrGKwa4JdvRMs2EGhAgMB\n"
    "AAGjggFvMIIBazAfBgNVHSMEGDAWgBRWc1hklfmSGrASKgRieaFAFYghSTAdBgNV\n"
    "HQ4EFgQU2LPS8kwDXVRDQ6AmyEVq9BSUg8gwDgYDVR0PAQH/BAQDAgGGMBIGA1Ud\n"
    "EwEB/wQIMAYBAf8CAQAwEwYDVR0lBAwwCgYIKwYBBQUHAwEwEwYDVR0gBAwwCjAI\n"
    "BgZngQwBAgEwVAYDVR0fBE0wSzBJoEegRYZDaHR0cDovL2NybC5zZWN0aWdvLmNv\n"
    "bS9TZWN0aWdvUHVibGljU2VydmVyQXV0aGVudGljYXRpb25Sb290UjQ2LmNybDCB\n"
    "hAYIKwYBBQUHAQEEeDB2ME8GCCsGAQUFBzAChkNodHRwOi8vY3J0LnNlY3RpZ28u\n"
    "Y29tL1NlY3RpZ29QdWJsaWNTZXJ2ZXJBdXRoZW50aWNhdGlvblJvb3RSNDYucDdj\n"
    "MCMGCCsGAQUFBzABhhdodHRwOi8vb2NzcC5zZWN0aWdvLmNvbTANBgkqhkiG9w0B\n"
    "AQwFAAOCAgEACOvvO/Uq3OyaQKB1Msw2zX78DHKbvJd9GOT1c9RdWa3wyTRtpRrD\n"
    "1gB9ReJYtkufuep7a4Eyw4El3kYqSH4Rvp+6GWuIxyy7AS3RP6hw9nZVOa+b8qeB\n"
    "qocscmn/uYEgs60YrFs/hsvKTC0sIiQzx2m54nUeSTShFswp9PeU2UmQ3cLt0kHN\n"
    "KX0oZALoPatj5nbeUiRJi1ZKITM9hVSciLaLmDFIEcKIwXoxGTLgl0GtuzSdBdGM\n"
    "SlYwfwLLSjRxhCP+3AKpLpiS7ri6zaqUO2Gmrq3tie612lVxjvAb0Zn5cyDMWKyh\n"
    "ZJM48JOIZVVh2IylhTY7lQ1ay9H3wfgOiI5S3zwGXlQjA0G4fHP5ZUxLFZGtOzgm\n"
    "EDewjT160M1WvOWtmtzEwyi8kgkrJ1iKfqB8F+HTw47dj17ifWro6wzuFvJqop0S\n"
    "5wRR6rPgC2vbM4c9FsZFxmH9hHxgtNLiPzyNcuLFvyNJN4Td2Sa0Dc/BxsxvKZwF\n"
    "k8/JYaVPHACEXqBOPM7rSOMcL8NppkkfuMojqNcRxq4hc9nEZUJwdYDyPGSbT2yV\n"
    "SXRMnztlol4HXxv4lM9iDlGZNCchAgmBWGItJt78kDQwEDBPanQ2kdV2MaInYWHB\n"
    "ipX6Qu9hY9zTvxtisSOClWNaL5WtK8Rg8iLd6ZXCEu5s5G8z2XL/BhA=\n"
    "-----END CERTIFICATE-----\n";
