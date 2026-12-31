# file(READ) in text mode folds CRLF to LF. Keep all other whitespace,
# including the final newline. Unknown formats and assets are byte-exact.
function(fcc_source_hash path output)
  if(path MATCHES "/LICENSE$|[.](cfg|cmake|comp|cpp|css|cu|hpp|html|in|js|json|lua|md|mm|ps1|py|rc|txt)$")
    file(READ "${path}" text)
    string(SHA256 digest "${text}")
  else()
    file(SHA256 "${path}" digest)
  endif()
  set(${output} "${digest}" PARENT_SCOPE)
endfunction()
