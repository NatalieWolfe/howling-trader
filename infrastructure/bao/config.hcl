ui            = false
disable_mlock = true

storage "file" {
  path = "/openbao/file"
}

listener "tcp" {
  address     = "0.0.0.0:8200"
  tls_disable = true
}

seal "static" {
  current_key_id = "howling-static-1"
  current_key    = "file:///openbao/unseal/static.key"
}
