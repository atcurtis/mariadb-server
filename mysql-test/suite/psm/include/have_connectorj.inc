# jdbc:default:connection needs MariaDB Connector/J on the class path of the
# Java language's test options
if (!$PSMJAVA_CONNECTORJ)
{
  --skip Needs MariaDB Connector/J
}
