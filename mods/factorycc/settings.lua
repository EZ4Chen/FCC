local transport=require("scripts.transport")
data:extend{{
  type="int-setting",
  name=transport.setting,
  setting_type="runtime-per-user",
  minimum_value=1,maximum_value=65535,
  default_value=transport.defaultPort
},{
  type="bool-setting",
  name=require("scripts.technology").setting,
  setting_type="runtime-per-user",
  default_value=false
}}
